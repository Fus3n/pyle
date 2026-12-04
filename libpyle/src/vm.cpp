#include "pyle/vm.hpp"
#include <fmt/printf.h>
#include <sstream>
#include <string>
#include <variant>
#include "pyle/bytecode.hpp"
#include "pyle/std/std_array.hpp"
#include "pyle/std/std_string.hpp"
#include "pyle/std/std_coro.hpp"
#include "pyle/std/std_map.hpp"
#include "pyle/std/std_bytes.hpp"
#include "pyle/std/std_tuple.hpp"
#include "pyle/std/std_bytes_builder.hpp"
#include "pyle/value.hpp"

namespace pyle {
    constexpr size_t INITIAL_THRESHOLD = 256;
    size_t gc_threshold = INITIAL_THRESHOLD;

    PYLE_FORCEINLINE void sync_frame_cache(CallFrame* f, Function& fn,
                                const uint32_t*& instr_data, const uint32_t*& ip,
                                const uint32_t*& ip_end, const Value*& const_pool,
                                size_t& const_pool_size, Chunk*& cur_chunk) {
        instr_data = fn.chunk.instr.data();
        ip = instr_data + f->ip;
        ip_end = instr_data + fn.chunk.instr.size();
        const_pool = fn.chunk.const_pool.data();
        const_pool_size = fn.chunk.const_pool.size();
        cur_chunk = &fn.chunk;
    }

    void VM::grow_stack() {
        size_t new_capacity = stack_capacity * 2;
        Value* new_stack = new Value[new_capacity];

        size_t current_size = sp - stack;

        for (size_t i = 0; i < current_size; ++i) {
            new_stack[i] = stack[i];
        }

        delete [] stack;
        stack = new_stack;
        sp = stack + current_size;
        stack_end = stack + new_capacity;
        stack_capacity = new_capacity;
    }

    bool VM::is_truthy(const Value& v) {
        switch (v.tag) {
            case Value::Tag::None:  return false;
            case Value::Tag::Bool:  return v.as_bool;
            case Value::Tag::Int:   return v.as_int != 0;
            case Value::Tag::Float: return v.as_float != 0.0;
            default:                return true;
        }
    }

    Value VM::canonicalize_map_key(const Value& key) {
        if (key.tag != Value::Tag::StringRef) return key;
        const std::string& str = std::get<std::string>(heap[key.as_ref].data);
        return Value(Value::Tag::StringRef, intern_string(str));
    }

    HeapIdx VM::intern_string(std::string_view str) {
        std::lock_guard<std::recursive_mutex> lock(vm_mutex);
        auto it = interned_strings.find(str);
        if (it != interned_strings.end()) {
            return it->second;
        }

        HeapIdx idx = alloc_permanent(Object(std::string(str)));
        auto& stored = std::get<std::string>(heap[idx].data);
        interned_strings.try_emplace(stored, idx);
        return idx;
    }

    HeapIdx VM::build_closure_for_call(HeapIdx fn_idx, CallFrame* caller_frame) {
        Function& fn = std::get<Function>(heap[fn_idx].data);

        if (fn.upvalues.empty()) {
            auto it = closure_memo.find(fn_idx);
            if (it != closure_memo.end()) {
                return it->second;
            }
        }

        Closure closure;
        closure.function = fn_idx;
        for (const auto& uv : fn.upvalues) {
            if (uv.is_local) {
                closure.upvalues.push_back(capture_upvalue(caller_frame->stack_base + uv.index));
            } else {
                Closure& parent_closure = std::get<Closure>(heap[caller_frame->closure].data);
                closure.upvalues.push_back(parent_closure.upvalues[uv.index]);
            }
        }
        HeapIdx idx = alloc(Object(closure));

        if (fn.upvalues.empty()) {
            closure_memo[fn_idx] = idx;
        }
        return idx;
    }

    bool VM::instantiate_struct(HeapIdx struct_type_idx, int arg_count, CallFrame* current_frame) {
        StructType& type = std::get<StructType>(heap[struct_type_idx].data);
        if (arg_count > type.field_names.size()) {
            runtime_error(RuntimeError::ArgumentError, fmt::format("Too many arguments. Expected at most {}.", type.field_names.size())); 
            return false;
        }

            HeapIdx fn_idx = type.special_methods[static_cast<size_t>(SpecialMethod::Init)];
        bool has_init = (fn_idx != 0);
        Function* init_fn = has_init ? &std::get<Function>(heap[fn_idx].data) : nullptr;

        Struct instance;
        instance.type_idx = struct_type_idx;
        instance.fields.resize(type.field_names.size());
        for (int i = 0; i < arg_count; i++) {
            const std::string& field_name = std::get<std::string>(heap[type.field_names[i]].data);

            if (!has_init && !field_name.empty() && field_name[0] == '_') {
                runtime_error(RuntimeError::ArgumentError, 
                    fmt::format("Cannot initialize private field '{}' during construction.", field_name));
                return false;
            }
                    
            instance.fields[i] = peek(arg_count - i);
        }

        for (size_t i = arg_count; i < type.field_names.size(); i++) {
            instance.fields[i] = Value();
        }

        HeapIdx idx = alloc(Object(instance));
        Value instance_val(Value::Tag::StructRef, idx);
        GCRoot _root(*this, idx, Value::Tag::StructRef);
        if (has_init) {
            Function& fn = std::get<Function>(heap[fn_idx].data);
            if (fn.arity != arg_count + 1) {
                runtime_error(RuntimeError::ArgumentError, fmt::format("_init expects {} args, got {}.", fn.arity - 1, arg_count)); 
                return false;
            }

            HeapIdx closure_idx = build_closure_for_call(fn_idx, current_frame);
            Value init_clos(Value::Tag::ClosureRef, closure_idx);

            if (sp == stack_end) grow_stack();
            std::copy_backward(sp - arg_count, sp, sp + 1);
            sp++;

            *(sp - 1 - arg_count) = instance_val;  // self
            *(sp - 2 - arg_count) = init_clos;     // closure

            CallFrame new_frame;
            new_frame.closure = closure_idx;
            new_frame.ip = 0;
            new_frame.stack_base = stack_size() - arg_count - 1;
            if (init_fn->module_env != 0) {
                new_frame.module_swap = true;
                new_frame.saved_globals_idx = globals_idx;
                new_frame.module_env_idx = init_fn->module_env;
                global_slots = &std::get<ArrayType>(heap[init_fn->module_env].data);
                globals_idx = init_fn->module_env;
            }
            frames[frame_count++] = new_frame;
            return true;
        } else {
            sp -= arg_count;
            set_top(instance_val);
            return false; 
        }
    }

    void VM::init_root_coroutine() {
        if (main_coroutine_idx == 0) {
            Coroutine root;
            root.stack = this->stack;
            root.sp = this->sp;
            root.stack_capacity = this->stack_capacity;
            root.frames = this->frames;
            root.frame_count = this->frame_count;
            root.frame_capacity = this->frame_capacity;
            root.state = Coroutine::State::Running;
            root.is_main = true;

            HeapIdx root_idx = alloc(Object(std::move(root)));
            main_coroutine_idx = root_idx;
            active_coroutine_idx = root_idx;
            
            Coroutine& main_c = std::get<Coroutine>(heap[root_idx].data);
            main_c.self_idx = root_idx;
        }
    }

    HeapIdx VM::alloc(Object obj) {
        if (!bulk_alloc) {
            std::lock_guard<std::recursive_mutex> lock(vm_mutex);
        }
        if (gc_enabled && free_list.empty() && heap.size() >= gc_threshold) {
            gc_collect();

            const size_t live_objects = heap.size() - free_list.size();
            gc_threshold = std::max(INITIAL_THRESHOLD, live_objects * 2);
        }

        if (!free_list.empty()) {
            const HeapIdx idx = free_list.back();
            free_list.pop_back();
            heap[idx] = std::move(obj);
            return idx;
        }

        const HeapIdx idx = heap.size();
        heap.push_back(std::move(obj));
        // `heap` may have been reallocated, invalidating any raw pointer into it
        // (such as `global_slots`, which points at a module's storage vector that
        // lives inside a heap Object). Re-derive the active globals pointer.
        if (globals_idx != HeapIdx(-1)) {
            global_slots = &std::get<ArrayType>(heap[globals_idx].data);
        }
        return idx;
    }

    HeapIdx VM::alloc_permanent(Object obj) {
        const HeapIdx idx = alloc(std::move(obj));
        heap[idx].permanent = true;
        return idx;
    }

    void VM::gc_sweep() {
        for (HeapIdx i = 0; i < heap.size(); ++i) {
            if (heap[i].permanent) continue;

            if (std::holds_alternative<std::monostate>(heap[i].data))
                continue;

            if (!heap[i].gc_marked) {
                if (auto* ud = std::get_if<NativeObject>(&heap[i].data)) {
                    if (ud->deleter && ud->ptr) {
                        ud->deleter(ud->ptr);
                    }
                }

                heap[i].data = std::monostate{};
                free_list.push_back(i);
            } else {
                heap[i].gc_marked = false;
            }
        }

        for (auto it = interned_strings.begin(); it != interned_strings.end();) {
            if (std::holds_alternative<std::monostate>(heap[it->second].data)) {
                it = interned_strings.erase(it);
            } else {
                ++it;
            }
        }
    }

    void VM::mark_value(const Value& val) {
        switch (val.tag) {
            case Value::Tag::StringRef:
            case Value::Tag::ArrayRef:
            case Value::Tag::NativeFuncRef:
            case Value::Tag::FuncRef:
            case Value::Tag::IteratorRef: 
            case Value::Tag::RangeRef: 
            case Value::Tag::ClosureRef: 
            case Value::Tag::UpvalueRef: 
            case Value::Tag::StructRef:
            case Value::Tag::StructTypeRef: 
            case Value::Tag::NativeObjectRef:
            case Value::Tag::MapRef: 
            case Value::Tag::CoroutineRef:
            case Value::Tag::BytesRef:
            case Value::Tag::BytesBuilderRef:
            case Value::Tag::TupleRef: {
                HeapIdx idx = val.as_ref;
                if (heap[idx].permanent) {
                    return;
                }
                if (!heap[idx].gc_marked) {
                    heap[idx].gc_marked = true;
                    gc_worklist.push_back(idx);
                }
                break;
            }
            default: break;
        }
    }

    void VM::gc_mark() {
        gc_worklist.clear(); 

        if (main_coroutine_idx != 0) {
            mark_value(Value(Value::Tag::CoroutineRef, main_coroutine_idx));
        }
        if (active_coroutine_idx != 0) {
            mark_value(Value(Value::Tag::CoroutineRef, active_coroutine_idx));
        }

        for (const Value& val : gc_roots) {
           mark_value(val);
        }

        for (Value* ptr = stack; ptr < sp; ++ptr) {
            mark_value(*ptr);
        }

        for (const Value& val : *global_slots) {
            mark_value(val);
        }

        for (const Value& val : root_globals) {
            mark_value(val);
        }

        for (HeapIdx uv_idx : open_upvalues) {
            mark_value(Value(Value::Tag::UpvalueRef, uv_idx));
        }

        for (const auto& [fn_idx, closure_idx] : closure_memo) {
            mark_value(Value(Value::Tag::ClosureRef, closure_idx));
        }

        auto mark_storage = [this](HeapIdx s) {
            if (s == HeapIdx(-1)) return;
            if (!heap[s].gc_marked) {
                heap[s].gc_marked = true;
                gc_worklist.push_back(s);
            }
        };
        mark_storage(globals_idx);
        for (HeapIdx gi : saved_globals_stack) {
            mark_storage(gi);
        }

        for (const auto& [name_idx, slot_idx] : global_slot_map) {
            mark_value(Value(Value::Tag::StringRef, name_idx));
        }

        for (const auto& [name_idx, slot_idx] : builtin_slot_map) {
            mark_value(Value(Value::Tag::StringRef, name_idx));
        }

        for (const auto& saved_map : saved_slot_maps_stack) {
            for (const auto& [name_idx, slot_idx] : saved_map) {
                mark_value(Value(Value::Tag::StringRef, name_idx));
            }
        }

        for (const auto& [name_idx, val] : loaded_modules) {
            mark_value(Value(Value::Tag::StringRef, name_idx)); 
            mark_value(val);
        }

        for (const auto& [str, idx] : interned_strings) {
            mark_value(Value(Value::Tag::StringRef, idx));
        }

        for (size_t i = 0; i < frame_count; ++i) {
            const auto& frame = frames[i];
            mark_value(Value(Value::Tag::ClosureRef, frame.closure)); 
            for (const Value &val: get_func_from_frame(frame).chunk.const_pool) {
                mark_value(val);
            }
        }

        while (!gc_worklist.empty()) {
            HeapIdx current = gc_worklist.back();
            gc_worklist.pop_back();

            if (const auto *array_ptr = std::get_if<ArrayType>(&heap[current].data)) {
                for (const Value &val: *array_ptr) {
                    mark_value(val);
                }
            } else if (const auto *struct_ptr = std::get_if<Struct>(&heap[current].data)) { 
                mark_value(Value(Value::Tag::StructTypeRef, struct_ptr->type_idx)); 
                for (const Value &val: struct_ptr->fields) {
                    mark_value(val);
                }
            } else if (const auto *type_ptr = std::get_if<StructType>(&heap[current].data)) {
                for (HeapIdx str_idx : type_ptr->field_names) {
                    mark_value(Value(Value::Tag::StringRef, str_idx)); 
                }
                for (auto [method_name_idx, fn_idx] : type_ptr->methods) {
                    mark_value(Value(Value::Tag::StringRef, method_name_idx));
                    mark_value(Value(Value::Tag::FuncRef, fn_idx));
                }
                for (HeapIdx fn_idx : type_ptr->special_methods) {
                    if (fn_idx != 0) {
                        mark_value(Value(Value::Tag::FuncRef, fn_idx));
                    }
                }
                for (auto [setter_name_idx, fn_idx] : type_ptr->setters) {
                    mark_value(Value(Value::Tag::StringRef, setter_name_idx));
                    mark_value(Value(Value::Tag::FuncRef, fn_idx));
                }
                for (auto [getter_name_idx, fn_idx] : type_ptr->getters) {
                    mark_value(Value(Value::Tag::StringRef, getter_name_idx));
                    mark_value(Value(Value::Tag::FuncRef, fn_idx));
                }

                if (type_ptr->native_constructor_idx != 0) {
                    mark_value(Value(Value::Tag::FuncRef, type_ptr->native_constructor_idx));
                }
            } else if (const auto *iter_ptr = std::get_if<Iterator>(&heap[current].data)) {
                mark_value(iter_ptr->container);
            } else if (const auto *closure_ptr = std::get_if<Closure>(&heap[current].data)) { 
                mark_value(Value(Value::Tag::FuncRef, closure_ptr->function));
                for (HeapIdx uv_idx : closure_ptr->upvalues) { 
                    mark_value(Value(Value::Tag::UpvalueRef, uv_idx));
                }
            } else if (const auto *uv_ptr = std::get_if<Upvalue>(&heap[current].data)) { 
                if (uv_ptr->location == &uv_ptr->closed) {
                   mark_value(uv_ptr->closed); 
                }
            } else if (const auto *map_ptr = std::get_if<MapObject>(&heap[current].data)) {
                for (const auto& [key, val] : map_ptr->entries) {
                    mark_value(key);
                    mark_value(val);
                }
            } else if (const auto *tuple_ptr = std::get_if<Tuple>(&heap[current].data)) {
                for (size_t i = 0; i < tuple_ptr->count; ++i) {
                    mark_value(tuple_ptr->items[i]);
                }
            } else if (const auto *fn_ptr = std::get_if<Function>(&heap[current].data)) {
                for (const Value &val: fn_ptr->chunk.const_pool) {
                    mark_value(val);
                }

                // Keep this functions module global storage alive.
                if (fn_ptr->module_env != 0) {
                    mark_value(Value(Value::Tag::ArrayRef, fn_ptr->module_env));
                }
            } else if (const auto *coro_ptr = std::get_if<Coroutine>(&heap[current].data)) {
                if (coro_ptr->closure_idx != 0) {
                    mark_value(Value(Value::Tag::ClosureRef, coro_ptr->closure_idx));
                }
                if (coro_ptr->caller_idx != 0) {
                    mark_value(Value(Value::Tag::CoroutineRef, coro_ptr->caller_idx));
                }
                if (coro_ptr->saved_globals_idx != HeapIdx(-1)) {
                    mark_value(Value(Value::Tag::ArrayRef, coro_ptr->saved_globals_idx));
                }
                mark_value(coro_ptr->task_error);

                // Trace evaluation stack and CallFrames only if suspended.
                // (Active coroutine elements are already marked natively on the VM stack)
                if (active_coroutine_idx == 0 || coro_ptr != &std::get<Coroutine>(heap[active_coroutine_idx].data)) {
                    for (Value* ptr = coro_ptr->stack; ptr < coro_ptr->sp; ++ptr) {
                        mark_value(*ptr);
                    }
                    for (size_t i = 0; i < coro_ptr->frame_count; ++i) {
                        const auto& frame = coro_ptr->frames[i];
                        mark_value(Value(Value::Tag::ClosureRef, frame.closure));
                    }
                }
            } else if (const auto *native_ptr = std::get_if<NativeObject>(&heap[current].data)) {
                mark_value(Value(Value::Tag::StructTypeRef, native_ptr->type_idx));
                if (native_ptr->marker) {
                    native_ptr->marker(native_ptr->ptr, *this);
                }
            }
        }
    }

    void VM::gc_collect() {
        std::lock_guard<std::recursive_mutex> lock(vm_mutex); 
        gc_mark();
        gc_sweep();
    }


    std::string VM::value_to_string(const Value &val) {
        std::unordered_set<HeapIdx> visited;
        std::stringstream ss;
        value_to_string_helper(val, visited, ss);
        return ss.str();
    }

    void VM::value_to_string_helper(const Value &val, std::unordered_set<HeapIdx> &visited, std::stringstream &ss) {
        switch (val.tag) {
            case Value::Tag::Int: ss << val.as_int; break;
            case Value::Tag::Float: ss << val.as_float; break;
            case Value::Tag::Bool: ss << (val.as_bool ? "true": "false"); break;
            case Value::Tag::None: ss << "none"; break;
            case Value::Tag::CoroutineRef: ss << "<coro>"; break;
            case Value::Tag::NativeFuncRef: ss << "<native_function>"; break;
            case Value::Tag::BytesBuilderRef: {
                const auto& vec = std::get<BytesType>(heap[val.as_ref].data);
                ss << "<bytes_builder size=" << vec.size() << ">";
                break;
            }
            case Value::Tag::BytesRef: {
                const auto& vec = std::get<BytesType>(heap[val.as_ref].data);
                ss << "<bytes " << vec.size() << ">";
                break;
            }
            case Value::Tag::StringRef: {
                ss << std::get<std::string>(heap[val.as_ref].data);
                break;
            }
            case Value::Tag::TupleRef: {
                const auto& t = std::get<Tuple>(heap[val.as_ref].data);
                ss << "(";
                for (size_t i = 0; i < t.count; ++i) {
                    if (i > 0) ss << ", ";
                    value_to_string_helper(t.items[i], visited, ss);
                }
                ss << ")";
                break;
            }
            case Value::Tag::FuncRef: {
                const auto& func = std::get<Function>(heap[val.as_ref].data);
                ss << "<function_ref(" << func.name << ")>";
                break; 
            }  
            case Value::Tag::ClosureRef: {
                const auto& clo = std::get<Closure>(heap[val.as_ref].data);
                const auto& func = std::get<Function>(heap[clo.function].data);
                ss << "<function " << func.name << " at 0x" << std::hex << val.as_ref << ">";
                break; 
            }
            case Value::Tag::ArrayRef: {
                HeapIdx idx = val.as_ref;
                if (visited.count(idx)) {
                    ss << "[" << idx << "]";
                    return;
                }
                visited.insert(idx);
                const auto& vec = std::get<ArrayType>(heap[idx].data);
                ss << "[";
                for (size_t i = 0; i < vec.size(); ++i) {
                    value_to_string_helper(vec[i], visited, ss);
                    if (i < vec.size() - 1)
                        ss << ", ";
                }
                ss << "]";

                visited.erase(idx);
                break;
            }
            case Value::Tag::StructTypeRef: {
                HeapIdx idx = val.as_ref;
                const auto& type = std::get<StructType>(heap[idx].data);
                ss << "struct {";
                for (size_t i = 0; i < type.field_names.size(); ++i) {
                    ss << std::get<std::string>(heap[type.field_names[i]].data);
                    if (i < type.field_names.size() - 1) ss << ", ";
                }
                ss << "}";
                break;
            }
            case Value::Tag::StructRef: {
                HeapIdx idx = val.as_ref;
                if (visited.count(idx)) {
                    ss << "{...}";
                    return;
                }
                visited.insert(idx);

                const auto& s = std::get<Struct>(heap[idx].data);
                const auto& type = std::get<StructType>(heap[s.type_idx].data);
                
                ss << "{";
                for (size_t i = 0; i < s.fields.size(); ++i) {
                    std::string field_name = std::get<std::string>(heap[type.field_names[i]].data);
                    ss << field_name << ": ";
                    value_to_string_helper(s.fields[i], visited, ss);
                    if (i < s.fields.size() - 1) {
                        ss << ", ";
                    }
                }
                ss << "}";
                visited.erase(idx);
                break;
            }
            case Value::Tag::RangeRef: {
                HeapIdx idx = val.as_ref;
                const auto& r = std::get<Range>(heap[idx].data);
                ss << r.start << ".." << r.end;
                break;
            }
            case Value::Tag::MapRef: {
                HeapIdx idx = val.as_ref;
                if (visited.count(idx)) {
                    ss << "{...}";
                    return;
                }
                visited.insert(idx);

                const auto& map = std::get<MapObject>(heap[idx].data).entries;
                ss << "{";
                size_t i = 0;

                for (const auto& [key, map_val] : map) {
                    value_to_string_helper(key, visited, ss);
                    ss << ": ";
                    value_to_string_helper(map_val, visited, ss);
                    if (++i < map.size()) {
                        ss << ", ";
                    }
                }
                ss << "}";
                visited.erase(idx);
                break;
            }
            case Value::Tag::NativeObjectRef: {
                HeapIdx idx = val.as_ref;
                NativeObject& ud = std::get<NativeObject>(heap[idx].data);
                if (ud.type_idx != 0 && ud.type_idx < heap.size() &&
                    std::holds_alternative<StructType>(heap[ud.type_idx].data)) {
                    const auto& type = std::get<StructType>(heap[ud.type_idx].data);
                    if (type.name_idx != 0 && type.name_idx < heap.size() &&
                        std::holds_alternative<std::string>(heap[type.name_idx].data)) {
                        ss << "<" << std::get<std::string>(heap[type.name_idx].data) << " " << ud.ptr << ">";
                        break;
                    }
                }
                ss << "<native_object " << ud.ptr << ">";
                break;
            }
            default:
                ss << "HeapRef(" << val.as_ref << ")";
        }
    }

    pyle::Value VM::get_global(const std::string& name) {
        std::lock_guard<std::recursive_mutex> lock(vm_mutex);
        
        HeapIdx name_idx = intern_string(name);
        auto it = global_slot_map.find(name_idx);
        if (it != global_slot_map.end()) {
            return (*global_slots)[it->second];
        }
        return pyle::Value(); 
    }

    pyle::Value VM::call_func_raw(pyle::Value callee, const std::vector<pyle::Value>& args) {
        if (callee.tag != Value::Tag::ClosureRef && callee.tag != Value::Tag::FuncRef) {
            runtime_error(RuntimeError::Type, "Provided Value is not a callable Pyle function.");
            return pyle::Value();
        }

        Chunk call_chunk;
        
        call_chunk.const_pool.push_back(callee);
        call_chunk.instr.push_back(encode(OpCode::LOAD_CONST, 0));
        call_chunk.lines.push_back(0);
        
        for (size_t i = 0; i < args.size(); ++i) {
            call_chunk.const_pool.push_back(args[i]);
            call_chunk.instr.push_back(encode(OpCode::LOAD_CONST, i + 1));
            call_chunk.lines.push_back(0);
        }
        
        call_chunk.instr.push_back(encode(OpCode::CALL, args.size()));
        call_chunk.lines.push_back(0);
        
        call_chunk.instr.push_back(encode(OpCode::HALT, 0));
        call_chunk.lines.push_back(0);
        
        execute(std::move(call_chunk));

        pyle::Value result = last_result;
        last_result = pyle::Value();

        return result;
    }

    void VM::ensure_call_trampoline() {
        if (call_trampoline_idx != HeapIdx(-1)) return;
        Chunk tram;
        tram.instr.push_back(encode(OpCode::HALT, 0));
        tram.lines.push_back(0);
        Function tram_fn;
        tram_fn.name = "__call_trampoline";
        tram_fn.arity = 0;
        tram_fn.chunk = std::move(tram);
        HeapIdx fn_idx = alloc_permanent(Object(std::move(tram_fn)));
        Closure tram_cl;
        tram_cl.function = fn_idx;
        call_trampoline_idx = alloc_permanent(Object(std::move(tram_cl)));
    }

    pyle::Value VM::call_func1(pyle::Value callee, pyle::Value arg) {
        return call_func_n(callee, &arg, 1);
    }

    pyle::Value VM::call_func_n(pyle::Value callee, const pyle::Value* args, size_t count) {
        if (callee.tag != Value::Tag::ClosureRef) {
            if (count == 0) return call_func_raw(callee, {});
            std::vector<pyle::Value> vec(args, args + count);
            return call_func_raw(callee, vec);
        }
        Closure& cl = std::get<Closure>(heap[callee.as_ref].data);
        Function& fn = std::get<Function>(heap[cl.function].data);
        if (fn.arity != static_cast<int>(count)) {
            runtime_error(RuntimeError::ArgumentError, fmt::format("Expected {} args, got {}.", fn.arity, count));
            return pyle::Value();
        }
        if (frame_count + 1 >= frame_capacity) {
            runtime_error(RuntimeError::Runtime, "Stack overflow (too many call frames).");
            return pyle::Value();
        }
        ensure_call_trampoline();
        panicked = false;
        clear_pending();
        size_t saved_sp_offset = sp - stack;
        size_t saved_frame_count = frame_count;
        HeapIdx saved_globals_idx = globals_idx;
        std::vector<Value>* saved_global_slots = global_slots;
        push(pyle::Value());
        push(callee);
        for (size_t i = 0; i < count; ++i) push(args[i]);
        CallFrame tram_frame;
        tram_frame.closure = call_trampoline_idx;
        tram_frame.ip = 0;
        tram_frame.stack_base = stack_size() - count - 1;
        frames[frame_count++] = tram_frame;
        CallFrame new_frame;
        new_frame.closure = callee.as_ref;
        new_frame.ip = 0;
        new_frame.stack_base = stack_size() - count;
        if (fn.module_env != 0) {
            new_frame.module_swap = true;
            new_frame.saved_globals_idx = globals_idx;
            new_frame.module_env_idx = fn.module_env;
            global_slots = &std::get<ArrayType>(heap[fn.module_env].data);
            globals_idx = fn.module_env;
        }
        frames[frame_count++] = new_frame;
        run_loop();
        pyle::Value result = last_result;
        last_result = pyle::Value();
        sp = stack + saved_sp_offset;
        frame_count = saved_frame_count;
        globals_idx = saved_globals_idx;
        global_slots = saved_global_slots;
        return result;
    }

    static Value pcall_key(VM& vm, const char* name) {
        return Value(Value::Tag::StringRef, vm.intern_string(name));
    }

    static bool is_heap_tag(Value::Tag tag) {
        switch (tag) {
            case Value::Tag::Int:
            case Value::Tag::Float:
            case Value::Tag::Bool:
            case Value::Tag::None:
                return false;
            default:
                return true;
        }
    }

    pyle::Value VM::make_pcall_result(bool ok, Value payload) {
        MapType out;
        out[pcall_key(*this, "ok")] = Value(ok);
        out[pcall_key(*this, ok ? "value" : "error")] = payload;
        HeapIdx idx = alloc(Object(std::move(out)));
        return Value(Value::Tag::MapRef, idx);
    }

    pyle::Value VM::build_error_value(Coroutine& coro) {
        std::string type = std::move(coro.pending_type);
        std::string msg = std::move(coro.pending_msg);
        std::vector<TraceFrame> trace = std::move(coro.pending_trace);
        coro.pending_type.clear();
        coro.pending_msg.clear();
        coro.pending_trace.clear();
        MapType err;
        err[pcall_key(*this, "type")] = Value(Value::Tag::StringRef, intern_string(type));
        err[pcall_key(*this, "message")] = Value(Value::Tag::StringRef, intern_string(msg));
        HeapIdx err_idx = alloc(Object(std::move(err)));
        GCRoot err_guard(*this, err_idx, Value::Tag::MapRef);
        HeapIdx arr_idx = alloc(Object(ArrayType{}));
        std::get<MapObject>(heap[err_idx].data).entries[pcall_key(*this, "trace")] = Value(Value::Tag::ArrayRef, arr_idx);
        for (const TraceFrame& f : trace) {
            HeapIdx f_idx = alloc(Object(MapType{}));
            std::get<ArrayType>(heap[arr_idx].data).push_back(Value(Value::Tag::MapRef, f_idx));
            auto& entries = std::get<MapObject>(heap[f_idx].data).entries;
            entries[pcall_key(*this, "function")] = Value(Value::Tag::StringRef, intern_string(f.func));
            entries[pcall_key(*this, "file")] = Value(Value::Tag::StringRef, intern_string(f.file));
            entries[pcall_key(*this, "line")] = Value(static_cast<int64_t>(f.line));
        }
        return Value(Value::Tag::MapRef, err_idx);
    }

    pyle::Value VM::pcall_invoke(pyle::Value callee, const pyle::Value* args, size_t count) {
        Coroutine* coro = active_coro();
        if (!coro) {
            runtime_error(RuntimeError::Runtime, "pcall invoked with no active coroutine.");
            return pyle::Value();
        }
        if (panicked) {
            pyle::Value err = build_error_value(*coro);
            panicked = false;
            return make_pcall_result(false, err);
        }
        PCallCheckpoint cp;
        cp.frame_count = frame_count;
        cp.sp_offset = static_cast<size_t>(sp - stack);
        cp.saved_globals_idx = globals_idx;
        HeapIdx owner_idx = active_coroutine_idx;
        coro->pcall_stack.push_back(cp);
        pyle::Value result;
        if (callee.tag == Value::Tag::NativeFuncRef && heap_valid(callee.as_ref)) {
            NativeFn native = std::get<NativeFn>(heap[callee.as_ref].data);
            ArgView args_view{count > 0 ? args : nullptr, count};
            result = native(*this, args_view);
        } else if (callee.tag == Value::Tag::StructTypeRef && heap_valid(callee.as_ref) &&
            std::get<StructType>(heap[callee.as_ref].data).native_constructor_idx != 0) {
            NativeFn native = std::get<NativeFn>(
                heap[std::get<StructType>(heap[callee.as_ref].data).native_constructor_idx].data);
            ArgView args_view{count > 0 ? args : nullptr, count};
            result = native(*this, args_view);
        } else {
            result = call_func_n(callee, args, count);
        }
        coro = nullptr;
        if (heap_valid(owner_idx) && std::holds_alternative<Coroutine>(heap[owner_idx].data)) {
            coro = &std::get<Coroutine>(heap[owner_idx].data);
            if (!coro->pcall_stack.empty()) coro->pcall_stack.pop_back();
        }
        if (panicked && coro) {
            panicked = false;
            bool cross = active_coroutine_idx != owner_idx;
            Coroutine* failed = active_coro();
            pyle::Value err = build_error_value((cross && failed) ? *failed : *coro);
            GCRoot err_guard(*this, err.as_ref, pyle::Value::Tag::MapRef);
            if (cross && failed) {
                PCallCheckpoint guard = failed->resume_guard;
                for (size_t i = 0; i < open_upvalues.size();) {
                    Upvalue& uv = std::get<Upvalue>(heap[open_upvalues[i]].data);
                    if (uv.location >= failed->stack && uv.location < failed->stack + failed->stack_capacity) {
                        uv.closed = *(uv.location);
                        uv.location = &uv.closed;
                        open_upvalues.erase(open_upvalues.begin() + static_cast<ptrdiff_t>(i));
                    } else {
                        ++i;
                    }
                }
                failed->frame_count = guard.frame_count;
                failed->sp = failed->stack + guard.sp_offset;
                failed->saved_globals_idx = guard.saved_globals_idx;
                failed->state = Coroutine::State::Dead;
                load_coroutine_state(*coro);
                active_coroutine_idx = owner_idx;
                coro->state = Coroutine::State::Running;
            }
            for (size_t i = 0; i < open_upvalues.size();) {
                Upvalue& uv = std::get<Upvalue>(heap[open_upvalues[i]].data);
                if (uv.location < stack + cp.sp_offset || uv.location >= stack + stack_capacity) {
                    ++i;
                    continue;
                }
                uv.closed = *(uv.location);
                uv.location = &uv.closed;
                open_upvalues.erase(open_upvalues.begin() + static_cast<ptrdiff_t>(i));
            }
            sp = stack + cp.sp_offset;
            frame_count = cp.frame_count;
            globals_idx = cp.saved_globals_idx;
            global_slots = (globals_idx == HeapIdx(-1))
                ? &root_globals
                : &std::get<ArrayType>(heap[globals_idx].data);
            return make_pcall_result(false, err);
        }
        if (panicked) return pyle::Value();
        if (is_heap_tag(result.tag)) {
            GCRoot payload_guard(*this, result.as_ref, result.tag);
            return make_pcall_result(true, result);
        }
        return make_pcall_result(true, result);
    }

    bool VM::parse_error_map(Value v, std::string& type, std::string& msg,
        std::vector<TraceFrame>& trace) {
        type = "Error";
        msg.clear();
        trace.clear();
        Value target = v;
        if (target.tag == Value::Tag::MapRef && heap_valid(target.as_ref)) {
            const auto& entries = std::get<MapObject>(heap[target.as_ref].data).entries;
            auto it = entries.find(pcall_key(*this, "error"));
            if (it != entries.end() && it->second.tag == Value::Tag::MapRef) target = it->second;
        }
        if (target.tag != Value::Tag::MapRef || !heap_valid(target.as_ref)) return false;
        const auto& entries = std::get<MapObject>(heap[target.as_ref].data).entries;
        bool shaped = false;
        auto it = entries.find(pcall_key(*this, "type"));
        if (it != entries.end()) {
            type = value_to_string(it->second);
            shaped = true;
        }
        it = entries.find(pcall_key(*this, "message"));
        if (it != entries.end()) {
            msg = value_to_string(it->second);
            shaped = true;
        }
        it = entries.find(pcall_key(*this, "trace"));
        if (it != entries.end()) {
            shaped = true;
            if (it->second.tag == Value::Tag::ArrayRef && heap_valid(it->second.as_ref)) {
                const auto& arr = std::get<ArrayType>(heap[it->second.as_ref].data);
                for (const Value& e : arr) {
                    if (e.tag != Value::Tag::MapRef || !heap_valid(e.as_ref)) continue;
                    const auto& fe = std::get<MapObject>(heap[e.as_ref].data).entries;
                    TraceFrame f;
                    auto fi = fe.find(pcall_key(*this, "function"));
                    if (fi != fe.end() && fi->second.tag == Value::Tag::StringRef) {
                        f.func = std::get<std::string>(heap[fi->second.as_ref].data);
                    }
                    fi = fe.find(pcall_key(*this, "file"));
                    if (fi != fe.end() && fi->second.tag == Value::Tag::StringRef) {
                        f.file = std::get<std::string>(heap[fi->second.as_ref].data);
                    }
                    fi = fe.find(pcall_key(*this, "line"));
                    if (fi != fe.end() && fi->second.tag == Value::Tag::Int && fi->second.as_int >= 0) {
                        f.line = static_cast<size_t>(fi->second.as_int);
                    }
                    trace.push_back(std::move(f));
                }
            }
        }
        return shaped;
    }

    std::string VM::hint_for(const std::string& type, const std::string& msg) {
        for (RuntimeError kind : {RuntimeError::Type, RuntimeError::Name, RuntimeError::Index,
                RuntimeError::ZeroDivision, RuntimeError::StackUnderflow, RuntimeError::OutOfBounds,
                RuntimeError::ArgumentError, RuntimeError::Assertion, RuntimeError::Runtime}) {
            if (type == err_to_string(kind)) {
                return get_runtime_hint(kind, msg);
            }
        }
        return "";
    }

    void VM::raise_error(Value err) {
        Coroutine* coro = active_coro();
        if (panicked) return;
        std::string type;
        std::string msg;
        std::vector<TraceFrame> trace;
        if (parse_error_map(err, type, msg, trace)) {
            if (!coro) {
                panicked = true;
                print_error_report(type, msg, trace, hint_for(type, msg));
                return;
            }
        } else if (err.tag == Value::Tag::StringRef && heap_valid(err.as_ref)) {
            if (!coro) {
                runtime_error(RuntimeError::Runtime, std::get<std::string>(heap[err.as_ref].data));
                return;
            }
            type = "Error";
            msg = std::get<std::string>(heap[err.as_ref].data);
            snapshot_trace(*coro);
            trace = coro->pending_trace;
        } else {
            runtime_error(RuntimeError::Type, "raise expects an error map or string.");
            return;
        }
        coro->pending_type = type;
        coro->pending_msg = msg;
        coro->pending_trace = std::move(trace);
        panicked = true;
        if (coro->pcall_stack.empty()) {
            print_error_report(type, msg, coro->pending_trace, hint_for(type, msg));
        }
    }

    void VM::print_trace(pyle::Value err) {
        std::string type = "Error";
        std::string msg;
        std::vector<TraceFrame> trace;
        Value target = err;
        if (target.tag == Value::Tag::MapRef && heap_valid(target.as_ref)) {
            const auto& entries = std::get<MapObject>(heap[target.as_ref].data).entries;
            auto it = entries.find(pcall_key(*this, "ok"));
            if (it != entries.end() && it->second.tag == Value::Tag::Bool && it->second.as_bool) {
                fmt::print(stderr, "print_trace: pcall succeeded, nothing to print.\n\n");
                return;
            }
        }
        parse_error_map(err, type, msg, trace);
        print_error_report(type, msg, trace, hint_for(type, msg));
    }

    void VM::dump_op_profile() {
        static const char* names[] = {
            "LOAD_CONST", "LOAD_LOCAL", "SET_LOCAL", "LOAD_GLOBAL_SLOT",
            "SET_GLOBAL_SLOT", "DEFINE_GLOBAL_SLOT", "SET_LOCAL_POP", "INC_LOCAL",
            "DEC_LOCAL", "SET_GLOBAL_SLOT_POP", "GET_ITER", "FOR_ITER",
            "NEW_RANGE", "CLOSURE", "LOAD_UPVALUE", "SET_UPVALUE",
            "SET_UPVALUE_POP", "GET_FIELD", "SET_FIELD", "ADD",
            "SUB", "MUL", "DIV", "MOD", "NEG",
            "EQ", "NEQ", "LT", "LTE", "GT",
            "GTE", "NOT", "JUMP", "JUMP_IF_FALSE", "JUMP_IF_TRUE",
            "POP_JUMP_IF_FALSE", "POP_JUMP_IF_TRUE", "LOOP",             "CALL", "CALL_METHOD",
            "RETURN", "POP", "NEW_ARRAY", "NEW_MAP", "CALL_KW",
            "GET_INDEX", "SET_INDEX", "YIELD", "HALT", "APPEND", "JUMP_IF_NOT_ARRAY",
            "CLOSE_UPVALUES", "BAND", "BOR", "BXOR", "SHL", "SHR", "BNOT",
            "INDEX_GET_LOCAL", "INDEX_SET_LOCAL", "INC_INDEX_LOCAL", "DEC_INDEX_LOCAL",
        };
        static_assert(static_cast<int>(OpCode::HALT) == 48, "opcode table out of sync");
        static_assert(static_cast<int>(OpCode::JUMP_IF_NOT_ARRAY) == 50, "opcode table out of sync");
        static_assert(static_cast<int>(OpCode::CLOSE_UPVALUES) == 51, "opcode table out of sync");
        static_assert(static_cast<int>(OpCode::BNOT) == 57, "opcode table out of sync");
        static_assert(static_cast<int>(OpCode::DEC_INDEX_LOCAL) == 61, "opcode table out of sync");
        uint64_t total = 0;
        for (int i = 0; i <= 61; ++i) total += op_counts[i];
        std::vector<int> order;
        for (int i = 0; i <= 61; ++i) {
            if (op_counts[i] > 0) order.push_back(i);
        }
        std::sort(order.begin(), order.end(),
            [&](int a, int b) { return op_counts[a] > op_counts[b]; });
        fmt::print(stderr, "--- pyle op profile ({} total) ---\n", total);
        for (int i : order) {
            fmt::print(stderr, "  {:20} {:12} {:5.1f}%\n",
                names[i], op_counts[i], 100.0 * op_counts[i] / (total ? total : 1));
        }
    }

    Coroutine* VM::active_coro() {
        if (active_coroutine_idx == 0) return nullptr;
        if (!heap_valid(active_coroutine_idx)) return nullptr;
        Object& obj = heap[active_coroutine_idx];
        if (!std::holds_alternative<Coroutine>(obj.data)) return nullptr;
        return &std::get<Coroutine>(obj.data);
    }

    TraceFrame VM::describe_frame(CallFrame& frame) {
        Function& func = get_func_from_frame(frame);
        size_t line = 0;
        if (frame.ip > 0 && frame.ip <= func.chunk.lines.size()) {
            line = func.chunk.lines[frame.ip - 1];
        }
        TraceFrame tf;
        tf.func = func.name;
        tf.file = func.source_file.empty() ? std::string(script_name) : func.source_file;
        tf.line = line + 1;
        return tf;
    }

    void VM::snapshot_trace(Coroutine& coro) {
        coro.pending_trace.clear();
        coro.pending_trace.reserve(frame_count);
        for (size_t i = 0; i < frame_count; ++i) {
            if (frames[i].closure == call_trampoline_idx) continue;
            coro.pending_trace.push_back(describe_frame(frames[i]));
        }
    }

    void VM::clear_pending() {
        Coroutine* coro = active_coro();
        if (!coro) return;
        coro->pending_type.clear();
        coro->pending_msg.clear();
        coro->pending_trace.clear();
    }

    static std::string_view code_line(std::string_view src, size_t target_line) {
        size_t current_line = 0;
        size_t start = 0;
        for (size_t i = 0; i < src.size(); ++i) {
            if (src[i] == '\n') {
                if (current_line == target_line) {
                    return src.substr(start, i - start);
                }
                start = i + 1;
                current_line++;
            }
        }
        if (current_line == target_line && start < src.size()) {
            return src.substr(start);
        }
        return "";
    }

    void VM::print_error_report(std::string_view type_str, std::string_view msg, const std::vector<TraceFrame>& trace, const std::string& hint) {
        for (const TraceFrame& f : trace) {
            fmt::print(stderr, "   --> {}:{}: (in function '{}')\n", f.file, f.line, f.func);
        }
        if (!trace.empty()) {
            std::string_view err_source = source_code;
            auto it = source_cache.find(trace.back().file);
            if (it != source_cache.end()) err_source = it->second;
            std::string_view line_text = code_line(err_source, trace.back().line - 1);
            if (!line_text.empty()) {
                fmt::print(stderr, " {:4d} | {}\n", trace.back().line, line_text);

                size_t first_non_space = 0;
                while (first_non_space < line_text.size() && (line_text[first_non_space] == ' ' || line_text[first_non_space] == '\t')) {
                    first_non_space++;
                }
                std::string carets = "        | ";
                for (size_t j = 0; j < first_non_space; ++j) {
                    if (line_text[j] == '\t') carets += '\t';
                    else carets += ' ';
                }
                carets += "\033[1;31m^^^^~\033[0m";
                fmt::print(stderr, "{}\n", carets);
            }
        }

        fmt::print(stderr, "\033[1;31m{}:\033[0m \033[1m{}\033[0m\n", type_str, msg);
        
        if (!hint.empty()) {
            fmt::print(stderr, "    \033[1;36mHint:\033[0m {}\n", hint);
        }
        fmt::print(stderr, "\n");
    }

    void VM::runtime_error(const RuntimeError &type, const std::string &msg) {
        Coroutine* coro = active_coro();
        if (!panicked) {
            if (coro) {
                snapshot_trace(*coro);
                coro->pending_type = std::string(err_to_string(type));
                coro->pending_msg = msg;
            }
            panicked = true;
        }
        if (frame_count == 0) {
            fmt::print(stderr, "\033[1;31m{}:\033[0m {}\n\n", err_to_string(type), msg);
            return;
        }

        if (coro) {
            HeapIdx start = active_coroutine_idx;
            HeapIdx ci = start;
            while (ci != 0 && heap_valid(ci)) {
                Object& o = heap[ci];
                if (!std::holds_alternative<Coroutine>(o.data)) break;
                Coroutine& c = std::get<Coroutine>(o.data);
                if (!c.pcall_stack.empty()) return;
                if (ci != start && c.state != Coroutine::State::Dead) return;
                ci = c.caller_idx;
                if (ci == start) break;
            }
        }
        std::vector<TraceFrame> live;
        live.reserve(frame_count);
        for (size_t i = 0; i < frame_count; ++i) {
            if (frames[i].closure == call_trampoline_idx) continue;
            live.push_back(describe_frame(frames[i]));
        }
        print_error_report(err_to_string(type), msg, live, get_runtime_hint(type, msg));
    }

    HeapIdx VM::capture_upvalue(size_t stack_index) {
        Value* local_ptr = &stack[stack_index];

        size_t pos = open_upvalues.size();
        for (size_t i = open_upvalues.size(); i-- > 0;) {
            Upvalue& uv = std::get<Upvalue>(heap[open_upvalues[i]].data);
            if (uv.location == local_ptr) {
                return open_upvalues[i];
            }
            if (uv.location < local_ptr) {
                pos = i + 1;
                break;
            }
            pos = i;
        }

        Upvalue uv;
        uv.location = local_ptr;
        HeapIdx idx = alloc(Object(uv));
        open_upvalues.insert(open_upvalues.begin() + static_cast<long>(pos), idx);
        return idx;
    }

    void VM::close_upvalues(Value* limit) {
        while (!open_upvalues.empty()) {
            Upvalue& uv = std::get<Upvalue>(heap[open_upvalues.back()].data);
            if (uv.location < limit) {
                break;
            }
            uv.closed = *(uv.location);
            uv.location = &uv.closed;
            open_upvalues.pop_back();
        }
    }

#define BINARY_OP(op, sync_expr) \
    do { \
        if (stack_size() < 2) { \
            sync_expr; \
            runtime_error(RuntimeError::StackUnderflow, "Not enough values in the stack to apply binary operation"); \
            return; \
        } \
        Value b = pop(); \
        Value a = peek();\
        if (a.tag == Value::Tag::Int && b.tag == Value::Tag::Int) { \
            set_top(Value(a.as_int op b.as_int)); \
        } else if ((a.tag == Value::Tag::Int || a.tag == Value::Tag::Float) && \
            (b.tag == Value::Tag::Int || b.tag == Value::Tag::Float)) { \
            double da = (a.tag == Value::Tag::Int) ? static_cast<double>(a.as_int) : a.as_float; \
            double db = (b.tag == Value::Tag::Int) ? static_cast<double>(b.as_int) : b.as_float; \
            set_top(Value(da op db));  \
        } else if (a.tag == Value::Tag::StringRef && b.tag == Value::Tag::StringRef) { \
            const std::string& sa = std::get<std::string>(heap[a.as_ref].data);\
            const std::string& sb = std::get<std::string>(heap[b.as_ref].data);\
            HeapIdx idx = alloc(Object(std::string(sa + sb)));\
            set_top(Value(Value::Tag::StringRef, idx));\
        } else { \
            std::string msg = fmt::format("Unsupported operand types. a.tag={}, b.tag={}", \
            a.tag_to_string(), b.tag_to_string()); \
            sync_expr; \
            runtime_error(RuntimeError::Type, msg); \
            return; \
        } \
    } while (false)

#define BITWISE_OP(op, sync_expr) \
    do { \
        if (stack_size() < 2) { \
            sync_expr; \
            runtime_error(RuntimeError::StackUnderflow, "Not enough values in the stack to apply bitwise operation"); \
            return; \
        } \
        Value b = pop(); \
        Value a = peek(); \
        if (a.tag == Value::Tag::Int && b.tag == Value::Tag::Int) { \
            set_top(Value(static_cast<int64_t>(static_cast<uint64_t>(a.as_int) op static_cast<uint64_t>(b.as_int)))); \
        } else { \
            std::string msg = fmt::format("Unsupported operand types for bitwise operation. a.tag={}, b.tag={}", \
            a.tag_to_string(), b.tag_to_string()); \
            sync_expr; \
            runtime_error(RuntimeError::Type, msg); \
            return; \
        } \
    } while (false)

#define COMPARISON_OP(op, sync_expr) \
    do { \
        if (stack_size() < 2) { \
            sync_expr; \
            runtime_error(RuntimeError::StackUnderflow, "Not enough values in the stack to apply comparison operation"); \
            return; \
        } \
        Value b = pop(); \
        Value a = peek(); \
        if (a.tag == Value::Tag::Int && b.tag == Value::Tag::Int) { \
            set_top(Value(a.as_int op b.as_int)); \
        } else if ((a.tag == Value::Tag::Int || a.tag == Value::Tag::Float) && \
            (b.tag == Value::Tag::Int || b.tag == Value::Tag::Float)) { \
            double da = (a.tag == Value::Tag::Int) ? static_cast<double>(a.as_int) : a.as_float; \
            double db = (b.tag == Value::Tag::Int) ? static_cast<double>(b.as_int) : b.as_float; \
            set_top(Value(da op db)); \
        } else { \
            std::string msg = fmt::format("Unsupported operand types for comparison. a.tag={}, b.tag={}", \
            a.tag_to_string(), b.tag_to_string()); \
            sync_expr; \
            runtime_error(RuntimeError::Type, msg); \
            return; \
        } \
    } while (false)


#if defined(__clang__) || defined(__GNUC__)
    #define PYLE_USE_COMPUTED_GOTO
#endif

#ifdef PYLE_PROFILE_OPS
    #define PYLE_COUNT_OP(instr) \
        do { if (profile_ops) op_counts[static_cast<uint8_t>(get_op(instr))]++; } while (false)
#else
    #define PYLE_COUNT_OP(instr) do {} while (false)
#endif

#ifdef PYLE_USE_COMPUTED_GOTO
    #define OP(name) op_##name:
    #define ARG get_operand(*(ip - 1))
#ifndef NDEBUG
    #define PYLE_DISPATCH_GUARD() \
        do { \
            if (panicked) return; \
            if (ip >= ip_end) { \
                frame->ip = ip - instr_data; \
                this->runtime_error(RuntimeError::OutOfBounds, "Instruction pointer out of bounds."); \
                return; \
            } \
        } while (false)
#else
    #define PYLE_DISPATCH_GUARD() do {} while (false)
#endif
    #define DISPATCH() \
        do { \
            PYLE_DISPATCH_GUARD(); \
            uint32_t instruction = *ip++; \
            PYLE_COUNT_OP(instruction); \
            goto *dispatch_table[static_cast<uint8_t>(get_op(instruction))]; \
        } while (false)
#else
    #define OP(name) case OpCode::name:
    #define ARG arg
#ifndef NDEBUG
    #define PYLE_DISPATCH_GUARD() \
        do { \
            if (panicked) return; \
            if (ip >= ip_end) { \
                sync_ip(); \
                runtime_error(RuntimeError::OutOfBounds, "Instruction pointer out of bounds."); \
                return; \
            } \
        } while (false)
#else
    #define PYLE_DISPATCH_GUARD() do {} while (false)
#endif
    #define DISPATCH() break
#endif

    void VM::execute(Chunk in_chunk) {
        size_t saved_sp_offset = sp - stack;
        size_t saved_frame_count = frame_count;
        std::string_view saved_source_code = source_code;
        std::string_view saved_script_name = script_name;

         struct ExecutionGuard {
            VM& vm;
            size_t saved_sp_offset;
            size_t saved_frame_count;
            std::string_view saved_source_code;
            std::string_view saved_script_name;
            int entry_depth;

            ~ExecutionGuard() {
                if (entry_depth == 0 &&
                    vm.main_coroutine_idx != 0 && vm.active_coroutine_idx != vm.main_coroutine_idx) {
                    Coroutine& active = std::get<Coroutine>(vm.heap[vm.active_coroutine_idx].data);
                    vm.save_coroutine_state(active);
                    active.state = Coroutine::State::Suspended;

                    Coroutine& main_c = std::get<Coroutine>(vm.heap[vm.main_coroutine_idx].data);
                    vm.load_coroutine_state(main_c);
                    vm.active_coroutine_idx = vm.main_coroutine_idx;
                }

                // Restore stack offset and execution context
                vm.sp = vm.stack + saved_sp_offset;
                vm.frame_count = saved_frame_count;
                vm.source_code = saved_source_code;
                vm.script_name = saved_script_name;
            }
        };
        ExecutionGuard guard{
            *this,
            saved_sp_offset,
            saved_frame_count,
            saved_source_code,
            saved_script_name,
            execute_depth
        };

        struct DepthDecrement {
            VM& vm;
            ~DepthDecrement() { vm.execute_depth--; }
        } depth_decrement{*this};
        execute_depth++;

        panicked = false;
        clear_pending();

        set_gc_enabled(false);

        init_root_coroutine();

        Function main_fn;
        main_fn.name = "main";
        main_fn.source_file = script_name;
        main_fn.chunk = std::move(in_chunk);
        
        HeapIdx main_func_idx = alloc(Object(std::move(main_fn)));
        HeapIdx main_closure_idx = alloc(Object(Closure{main_func_idx}));

        CallFrame root_frame;
        root_frame.closure = main_closure_idx;  
        root_frame.ip = 0;
        root_frame.stack_base = saved_sp_offset;

        if (frame_count == frame_capacity) {
            runtime_error(RuntimeError::Runtime, "Stack overflow (too many call frames).");
            return;
        }

        frames[frame_count++] = root_frame;

        gc_enabled = true;

        run_loop();
        while (panicked && deliver_task_failure()) {
            run_loop();
        }
    }

    bool VM::deliver_task_failure() {
        Coroutine* task = active_coro();
        if (!task || active_coroutine_idx == main_coroutine_idx) return false;
        task->task_error = build_error_value(*task);
        panicked = false;
        PCallCheckpoint guard = task->resume_guard;
        for (size_t i = 0; i < open_upvalues.size();) {
            Upvalue& uv = std::get<Upvalue>(heap[open_upvalues[i]].data);
            if (uv.location >= task->stack && uv.location < task->stack + task->stack_capacity) {
                uv.closed = *(uv.location);
                uv.location = &uv.closed;
                open_upvalues.erase(open_upvalues.begin() + static_cast<ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
        task->frame_count = guard.frame_count;
        task->sp = task->stack + guard.sp_offset;
        task->saved_globals_idx = guard.saved_globals_idx;
        task->state = Coroutine::State::Dead;
        HeapIdx caller_idx = task->caller_idx;
        bool driver_ok = caller_idx != 0 && heap_valid(caller_idx) &&
            std::holds_alternative<Coroutine>(heap[caller_idx].data) &&
            std::get<Coroutine>(heap[caller_idx].data).state != Coroutine::State::Dead;
        if (!driver_ok) {
            panicked = true;
            return false;
        }
        Coroutine& driver = std::get<Coroutine>(heap[caller_idx].data);
        load_coroutine_state(driver);
        active_coroutine_idx = caller_idx;
        if (sp == stack_end) grow_stack();
        push(Value());
        return true;
    }

    void VM::run_loop() {
        CallFrame* frame = &frames[frame_count - 1];
        
        Function& fn = get_func_from_frame(*frame);
        const uint32_t* instr_data;
        const uint32_t* ip;
        const uint32_t* ip_end;
        const Value* const_pool;
        size_t const_pool_size;
        Chunk* cur_chunk = nullptr;
        sync_frame_cache(frame, fn, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
        auto sync_ip = [&]() {
            frame->ip = ip - instr_data;
        };

        auto runtime_error = [&](const RuntimeError &type, const std::string &msg) {
            sync_ip();
            this->runtime_error(type, msg);
        };

#ifdef PYLE_USE_COMPUTED_GOTO
        const void* dispatch_table_storage[256];
        for (size_t i = 0; i < 256; ++i) {
            dispatch_table_storage[i] = &&op_Invalid;
        }
        {
            const void* labels[] = {
                &&op_LOAD_CONST,
                &&op_LOAD_LOCAL,
                &&op_SET_LOCAL,
                &&op_LOAD_GLOBAL_SLOT,
                &&op_SET_GLOBAL_SLOT,
                &&op_DEFINE_GLOBAL_SLOT,
                &&op_SET_LOCAL_POP,
                &&op_INC_LOCAL,
                &&op_DEC_LOCAL,
                &&op_SET_GLOBAL_SLOT_POP,
                &&op_GET_ITER,
                &&op_FOR_ITER,
                &&op_NEW_RANGE,
                &&op_CLOSURE,
                &&op_LOAD_UPVALUE,
                &&op_SET_UPVALUE,
                &&op_SET_UPVALUE_POP,
                &&op_GET_FIELD,
                &&op_SET_FIELD,
                &&op_ADD,
                &&op_SUB,
                &&op_MUL,
                &&op_DIV,
                &&op_MOD,
                &&op_NEG,
                &&op_EQ,
                &&op_NEQ,
                &&op_LT,
                &&op_LTE,
                &&op_GT,
                &&op_GTE,
                &&op_NOT,
                &&op_JUMP,
                &&op_JUMP_IF_FALSE,
                &&op_JUMP_IF_TRUE,
                &&op_POP_JUMP_IF_FALSE,
                &&op_POP_JUMP_IF_TRUE,
                &&op_LOOP,
                &&op_CALL,
                &&op_CALL_METHOD,
                &&op_RETURN,
                &&op_POP,
                &&op_NEW_ARRAY,
                &&op_NEW_MAP,
                &&op_CALL_KW,
                &&op_GET_INDEX,
                &&op_SET_INDEX,
                &&op_YIELD,
                &&op_HALT,
                &&op_APPEND,
                &&op_JUMP_IF_NOT_ARRAY,
                &&op_CLOSE_UPVALUES,
                &&op_BAND,
                &&op_BOR,
                &&op_BXOR,
                &&op_SHL,
                &&op_SHR,
                &&op_BNOT,
                &&op_INDEX_GET_LOCAL,
                &&op_INDEX_SET_LOCAL,
                &&op_INC_INDEX_LOCAL,
                &&op_DEC_INDEX_LOCAL,
                &&op_NEW_TUPLE
            };
            for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i) {
                dispatch_table_storage[i] = labels[i];
            }
        }
        const void* const* dispatch_table = dispatch_table_storage;
        if (ip >= ip_end) {
            runtime_error(RuntimeError::OutOfBounds, "Instruction pointer out of bounds.");
            return;
        }
        DISPATCH();
#else
        while (true) {
            PYLE_DISPATCH_GUARD();
            uint32_t instruction = *ip++;

            OpCode op = get_op(instruction);
            uint32_t arg = get_operand(instruction);
            PYLE_COUNT_OP(instruction);

            switch (op) {
#endif

                OP(LOAD_CONST) {
                    #ifndef NDEBUG
                    if (ARG >= const_pool_size) {
                        runtime_error(RuntimeError::OutOfBounds, "Load constant index out of bounds.");
                        return;
                    }
                    #endif
                    push(const_pool[ARG]);
                }
                DISPATCH();

                OP(POP) {
                    pop(); 
                }
                DISPATCH();

                OP(ADD) {
                    BINARY_OP(+, sync_ip()); 
                }
                DISPATCH();

                OP(SUB) {
                    BINARY_OP(-, sync_ip()); 
                }
                DISPATCH();

                OP(MUL) {
                    BINARY_OP(*, sync_ip()); 
                }
                DISPATCH();

                OP(DIV) {
                    if (stack_size() < 2) {
                        runtime_error(RuntimeError::StackUnderflow, "Stack underflow in division\n");
                        return;
                    }
                    Value b = peek();
                    if ((b.tag == Value::Tag::Int && b.as_int == 0) ||
                        (b.tag == Value::Tag::Float && b.as_float == 0.0)) {
                        runtime_error(RuntimeError::ZeroDivision, "Division by zero.");
                        return;
                    }
                    BINARY_OP(/, sync_ip());
                }
                DISPATCH();

                OP(MOD) {
                    if (stack_size() < 2) {
                        runtime_error(RuntimeError::StackUnderflow, "Not enough values in the stack to apply modulo");
                        return;
                    }
                    
                    Value b = pop();  
                    Value a = peek(); 
                    
                    if ((b.tag == Value::Tag::Int && b.as_int == 0) ||
                        (b.tag == Value::Tag::Float && b.as_float == 0.0)) {
                        runtime_error(RuntimeError::ZeroDivision, "Modulo by zero.");
                        return;
                    }

                    if (a.tag == Value::Tag::Int && b.tag == Value::Tag::Int) {
                        set_top(Value(a.as_int % b.as_int)); 
                    } else if ((a.tag == Value::Tag::Int || a.tag == Value::Tag::Float) &&
                            (b.tag == Value::Tag::Int || b.tag == Value::Tag::Float)) {
                        double da = (a.tag == Value::Tag::Int) ? static_cast<double>(a.as_int) : a.as_float;
                        double db = (b.tag == Value::Tag::Int) ? static_cast<double>(b.as_int) : b.as_float;
                        set_top(Value(std::fmod(da, db))); 
                    } else {
                        std::string msg = fmt::format("Unsupported operand types for modulo. a.tag={}, b.tag={}", 
                        static_cast<int>(a.tag), static_cast<int>(b.tag));
                        runtime_error(RuntimeError::Type, msg);
                        return;
                    }
                }
                DISPATCH();

                OP(BAND) {
                    BITWISE_OP(&, sync_ip());
                }
                DISPATCH();

                OP(BOR) {
                    BITWISE_OP(|, sync_ip());
                }
                DISPATCH();

                OP(BXOR) {
                    BITWISE_OP(^, sync_ip());
                }
                DISPATCH();

                OP(SHL) {
                    if (stack_size() < 2) {
                        sync_ip();
                        runtime_error(RuntimeError::StackUnderflow, "Not enough values in the stack to apply shift");
                        return;
                    }
                    Value b = pop();
                    Value a = peek();
                    if (a.tag != Value::Tag::Int || b.tag != Value::Tag::Int) {
                        std::string msg = fmt::format("Unsupported operand types for shift. a.tag={}, b.tag={}",
                        a.tag_to_string(), b.tag_to_string());
                        sync_ip();
                        runtime_error(RuntimeError::Type, msg);
                        return;
                    }
                    if (static_cast<uint64_t>(b.as_int) >= 64) [[unlikely]] {
                        if (b.as_int < 0) {
                            sync_ip();
                            runtime_error(RuntimeError::Type, "Negative shift count.");
                            return;
                        }
                        set_top(Value(int64_t{0}));
                    } else {
                        set_top(Value(static_cast<int64_t>(static_cast<uint64_t>(a.as_int) << static_cast<uint64_t>(b.as_int))));
                    }
                }
                DISPATCH();

                OP(SHR) {
                    if (stack_size() < 2) {
                        sync_ip();
                        runtime_error(RuntimeError::StackUnderflow, "Not enough values in the stack to apply shift");
                        return;
                    }
                    Value b = pop();
                    Value a = peek();
                    if (a.tag != Value::Tag::Int || b.tag != Value::Tag::Int) {
                        std::string msg = fmt::format("Unsupported operand types for shift. a.tag={}, b.tag={}",
                        a.tag_to_string(), b.tag_to_string());
                        sync_ip();
                        runtime_error(RuntimeError::Type, msg);
                        return;
                    }
                    if (static_cast<uint64_t>(b.as_int) >= 64) [[unlikely]] {
                        if (b.as_int < 0) {
                            sync_ip();
                            runtime_error(RuntimeError::Type, "Negative shift count.");
                            return;
                        }
                        set_top(Value(a.as_int < 0 ? int64_t{-1} : int64_t{0}));
                    } else {
                        set_top(Value(a.as_int >> static_cast<int>(b.as_int)));
                    }
                }
                DISPATCH();

                OP(BNOT) {
                    if (sp == stack) {
                        sync_ip();
                        runtime_error(RuntimeError::StackUnderflow, "Stack underflow in bitwise not.");
                        return;
                    }
                    Value a = peek();
                    if (a.tag != Value::Tag::Int) {
                        sync_ip();
                        runtime_error(RuntimeError::Type, fmt::format("Cannot apply bitwise not to type '{}'.", a.tag_to_string()));
                        return;
                    }
                    set_top(Value(static_cast<int64_t>(~static_cast<uint64_t>(a.as_int))));
                }
                DISPATCH();

                OP(EQ) {
                    Value b = pop();
                    Value a = peek();
                    if (a.tag == Value::Tag::StringRef && b.tag == Value::Tag::StringRef && a.as_ref != b.as_ref) {
                        set_top(Value(std::get<std::string>(heap[a.as_ref].data) == std::get<std::string>(heap[b.as_ref].data)));
                    } else {
                        set_top(Value(a == b));
                    }
                }
                DISPATCH();

                OP(NEQ) {
                    Value b = pop();
                    Value a = peek();
                    if (a.tag == Value::Tag::StringRef && b.tag == Value::Tag::StringRef && a.as_ref != b.as_ref) {
                        set_top(Value(std::get<std::string>(heap[a.as_ref].data) != std::get<std::string>(heap[b.as_ref].data)));
                    } else {
                        set_top(Value(a != b));
                    }
                }
                DISPATCH();

                OP(LT) {
                    COMPARISON_OP(<, sync_ip()); 
                }
                DISPATCH();

                OP(LTE) {
                    COMPARISON_OP(<=, sync_ip()); 
                }
                DISPATCH();

                OP(GT) {
                    COMPARISON_OP(>, sync_ip()); 
                }
                DISPATCH();

                OP(GTE) {
                    COMPARISON_OP(>=, sync_ip()); 
                }
                DISPATCH();

                OP(LOAD_LOCAL) {
                    push(stack[frame->stack_base + ARG]);
                }
                DISPATCH();

                OP(SET_LOCAL) {
                    stack[frame->stack_base + ARG] = peek();
                }
                DISPATCH();

                OP(LOAD_GLOBAL_SLOT) {
                    #ifndef NDEBUG
                    if (ARG >= global_slots->size()) {
                        runtime_error(RuntimeError::OutOfBounds, "Global slot out of bounds.");
                        return;
                    }
                    #endif
                    push((*global_slots)[ARG]);
                }
                DISPATCH();

                OP(SET_GLOBAL_SLOT) {
                    #ifndef NDEBUG
                    if (ARG >= global_slots->size()) {
                        runtime_error(RuntimeError::OutOfBounds, "Global slot out of bounds.");
                        return;
                    }
                    #endif
                    (*global_slots)[ARG] = peek();
                }
                DISPATCH();

                OP(DEFINE_GLOBAL_SLOT) {
                    while (ARG >= global_slots->size()) global_slots->push_back(Value());
                    (*global_slots)[ARG] = pop();
                }
                DISPATCH();

                OP(SET_LOCAL_POP) {
                    stack[frame->stack_base + ARG] = pop();
                }
                DISPATCH();

                OP(INC_LOCAL) {
                    Value& slot = stack[frame->stack_base + ARG];
                    if (slot.tag == Value::Tag::Int) {
                        slot.as_int++;
                    } else if (slot.tag == Value::Tag::Float) {
                        slot.as_float += 1.0;
                    } else {
                        sync_ip();
                        runtime_error(RuntimeError::Type, fmt::format(
                            "Unsupported operand types. a.tag={}, b.tag=int", slot.tag_to_string()));
                        return;
                    }
                }
                DISPATCH();

                OP(INC_INDEX_LOCAL) {
                    Value& container = stack[frame->stack_base + ARG];
                    Value index = pop();
                    if (container.tag == Value::Tag::ArrayRef) {
                        if (index.tag != Value::Tag::Int) {
                            runtime_error(RuntimeError::Type, fmt::format("Array index must be an integer, got '{}'.", index.tag_to_string()));
                            return;
                        }
                        auto& vec = std::get<ArrayType>(heap[container.as_ref].data);
                        if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(vec.size())) {
                            runtime_error(RuntimeError::Index, fmt::format("Array index {} out of bounds for size {}.", index.as_int, vec.size()));
                            return;
                        }
                        Value& elem = vec[index.as_int];
                        if (elem.tag == Value::Tag::Int) {
                            elem.as_int += 1;
                        } else if (elem.tag == Value::Tag::Float) {
                            elem.as_float += 1.0;
                        } else {
                            sync_ip();
                            runtime_error(RuntimeError::Type, fmt::format("Unsupported operand types. a.tag={}, b.tag=int", elem.tag_to_string()));
                            return;
                        }
                        push(elem);
                    } else if (container.tag == Value::Tag::MapRef) {
                        if (!is_hashable(index)) {
                            runtime_error(RuntimeError::Type, fmt::format("Unhashable type '{}' cannot be used as a map key.", index.tag_to_string()));
                            return;
                        }
                        index = canonicalize_map_key(index);
                        auto& map = std::get<MapObject>(heap[container.as_ref].data).entries;
                        auto it = map.find(index);
                        if (it == map.end()) {
                            sync_ip();
                            runtime_error(RuntimeError::Index, "Key not found in map.");
                            return;
                        }
                        Value& elem = it->second;
                        if (elem.tag == Value::Tag::Int) {
                            elem.as_int += 1;
                        } else if (elem.tag == Value::Tag::Float) {
                            elem.as_float += 1.0;
                        } else {
                            sync_ip();
                            runtime_error(RuntimeError::Type, fmt::format("Unsupported operand types. a.tag={}, b.tag=int", elem.tag_to_string()));
                            return;
                        }
                        push(elem);
                    } else {
                        runtime_error(RuntimeError::Type, fmt::format("Cannot apply '+=' to index on type '{}'.", container.tag_to_string()));
                        return;
                    }
                }
                DISPATCH();

                OP(DEC_INDEX_LOCAL) {
                    Value& container = stack[frame->stack_base + ARG];
                    Value index = pop();
                    if (container.tag == Value::Tag::ArrayRef) {
                        if (index.tag != Value::Tag::Int) {
                            runtime_error(RuntimeError::Type, fmt::format("Array index must be an integer, got '{}'.", index.tag_to_string()));
                            return;
                        }
                        auto& vec = std::get<ArrayType>(heap[container.as_ref].data);
                        if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(vec.size())) {
                            runtime_error(RuntimeError::Index, fmt::format("Array index {} out of bounds for size {}.", index.as_int, vec.size()));
                            return;
                        }
                        Value& elem = vec[index.as_int];
                        if (elem.tag == Value::Tag::Int) {
                            elem.as_int -= 1;
                        } else if (elem.tag == Value::Tag::Float) {
                            elem.as_float -= 1.0;
                        } else {
                            sync_ip();
                            runtime_error(RuntimeError::Type, fmt::format("Unsupported operand types. a.tag={}, b.tag=int", elem.tag_to_string()));
                            return;
                        }
                        push(elem);
                    } else if (container.tag == Value::Tag::MapRef) {
                        if (!is_hashable(index)) {
                            runtime_error(RuntimeError::Type, fmt::format("Unhashable type '{}' cannot be used as a map key.", index.tag_to_string()));
                            return;
                        }
                        index = canonicalize_map_key(index);
                        auto& map = std::get<MapObject>(heap[container.as_ref].data).entries;
                        auto it = map.find(index);
                        if (it == map.end()) {
                            sync_ip();
                            runtime_error(RuntimeError::Index, "Key not found in map.");
                            return;
                        }
                        Value& elem = it->second;
                        if (elem.tag == Value::Tag::Int) {
                            elem.as_int -= 1;
                        } else if (elem.tag == Value::Tag::Float) {
                            elem.as_float -= 1.0;
                        } else {
                            sync_ip();
                            runtime_error(RuntimeError::Type, fmt::format("Unsupported operand types. a.tag={}, b.tag=int", elem.tag_to_string()));
                            return;
                        }
                        push(elem);
                    } else {
                        runtime_error(RuntimeError::Type, fmt::format("Cannot apply '-=' to index on type '{}'.", container.tag_to_string()));
                        return;
                    }
                }
                DISPATCH();

                OP(DEC_LOCAL) {
                    Value& slot = stack[frame->stack_base + ARG];
                    if (slot.tag == Value::Tag::Int) {
                        slot.as_int--;
                    } else if (slot.tag == Value::Tag::Float) {
                        slot.as_float -= 1.0;
                    } else {
                        sync_ip();
                        runtime_error(RuntimeError::Type, fmt::format(
                            "Unsupported operand types. a.tag={}, b.tag=int", slot.tag_to_string()));
                        return;
                    }
                }
                DISPATCH();

                OP(SET_GLOBAL_SLOT_POP) {
                    (*global_slots)[ARG] = pop();
                }
                DISPATCH();

                OP(CALL) {
                    int arg_count = ARG;
                    if (stack_size() < arg_count + 1) {
                        runtime_error(RuntimeError::StackUnderflow, "Not enough values for call."); return;
                    }
                    Value callee = peek(arg_count + 1);
                    switch (callee.tag) {
                        case Value::Tag::ClosureRef: {
                            Closure& closure = std::get<Closure>(heap[callee.as_ref].data);
                            Function& fn = std::get<Function>(heap[closure.function].data);
                            if (fn.arity != arg_count) {
                                runtime_error(RuntimeError::ArgumentError, fmt::format("Expected {} args, got {}.", fn.arity, arg_count)); return;
                            }
                            sync_ip();
                            CallFrame new_frame;
                            new_frame.closure = callee.as_ref;
                            new_frame.ip = 0;
                            new_frame.stack_base = stack_size() - arg_count;
                                    if (fn.module_env != 0) {
                                        new_frame.module_swap = true;
                                        new_frame.saved_globals_idx = globals_idx;
                                        new_frame.module_env_idx = fn.module_env;
                                        global_slots = &std::get<ArrayType>(heap[fn.module_env].data);
                            globals_idx = fn.module_env;
                                    }
                            frames[frame_count++] = new_frame;
                            frame = &frames[frame_count - 1];
                            sync_frame_cache(frame, fn, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
                            break;
                        }
                        case Value::Tag::NativeFuncRef: {
                            NativeFn native = std::get<NativeFn>(heap[callee.as_ref].data);
                            const Value* args_ptr = arg_count > 0 ? (sp - arg_count) : nullptr;
                            ArgView args_view{args_ptr, static_cast<size_t>(arg_count)};
                            sync_ip();
                            Value result = native(*this, args_view);
                            if (panicked) return;
                            sp -= arg_count;
                            set_top(result);
                            break;
                        }
                        case Value::Tag::StructTypeRef: {
                            StructType& type = std::get<StructType>(heap[callee.as_ref].data);
                            
                            if (type.native_constructor_idx != 0) {
                                NativeFn native = std::get<NativeFn>(heap[type.native_constructor_idx].data);
                                const Value* args_ptr = arg_count > 0 ? (sp - arg_count) : nullptr;
                                ArgView args_view{args_ptr, static_cast<size_t>(arg_count)};
                                
                                sync_ip();
                                Value result = native(*this, args_view);
                                if (panicked) return;
                                sp -= arg_count;
                                set_top(result);
                            } else {
                                sync_ip();
                                if (instantiate_struct(callee.as_ref, arg_count, frame)) {
                                    frame = &frames[frame_count - 1];
                                    Function& fn_post_clos = get_func_from_frame(*frame);
                                    sync_frame_cache(frame, fn_post_clos, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
                                }
                            }
                            break;
                        }
                        default: {
                            runtime_error(RuntimeError::Type, "Object is not callable."); return;
                        }
                    }
                }
                DISPATCH();

                OP(RETURN) {
                    Value ret_val = peek();
                    size_t stack_base = frame->stack_base; 
                    bool was_module_frame = frame->module_swap;
                    close_upvalues(&stack[stack_base]);
                    if (was_module_frame) {
                        globals_idx = frame->saved_globals_idx;
                        global_slots = (globals_idx == HeapIdx(-1))
                            ? &root_globals
                            : &std::get<ArrayType>(heap[globals_idx].data);
                    }
                    frame_count--;

                    if (frame_count == 0) {
                        Coroutine& current = std::get<Coroutine>(heap[active_coroutine_idx].data);
                        current.state = Coroutine::State::Dead;

                        if (current.is_main) {
                            last_result = ret_val;
                            return;
                        }

                        HeapIdx target_idx = current.caller_idx;
                        if (target_idx == 0) {
                            runtime_error(RuntimeError::Runtime, "Coro completed but has no caller to yield back to.");
                            return;
                        }

                        Coroutine& target = std::get<Coroutine>(heap[target_idx].data);
                        this->load_coroutine_state(target);

                        push(ret_val);

                        active_coroutine_idx = target_idx;

                        frame = &frames[frame_count - 1];
                        Function& fn_next = get_func_from_frame(*frame);
                        sync_frame_cache(frame, fn_next, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);

                        #ifdef PYLE_USE_COMPUTED_GOTO
                        DISPATCH();
                        #else
                        break;
                        #endif
                    }

                    stack[stack_base - 1] = ret_val;
                    sp = stack + stack_base; 
                    frame = &frames[frame_count - 1];
                    Function& fn = get_func_from_frame(*frame);
                    sync_frame_cache(frame, fn, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
                }
                DISPATCH();

                OP(CLOSURE) {
                    Value fn_val = pop();
                    Function& fn = std::get<Function>(heap[fn_val.as_ref].data);

                    if (frame->module_swap && frame->module_env_idx != 0 && fn.module_env == 0) {
                        fn.module_env = frame->module_env_idx;
                    }

                    Closure closure;
                    closure.function = fn_val.as_ref;
                    
                    for (const auto& uv : fn.upvalues) {
                        if (uv.is_local) {
                            closure.upvalues.push_back(capture_upvalue(frame->stack_base + uv.index));
                        } else {
                            Closure& parent_closure = std::get<Closure>(heap[frame->closure].data);
                            closure.upvalues.push_back(parent_closure.upvalues[uv.index]);
                        }
                    }
                    
                    HeapIdx idx = alloc(Object(closure));
                    push(Value(Value::Tag::ClosureRef, idx));
                }
                DISPATCH();

                OP(LOAD_UPVALUE) {
                    Closure& closure = std::get<Closure>(heap[frame->closure].data);
                    Upvalue& uv = std::get<Upvalue>(heap[closure.upvalues[ARG]].data);
                    push(*(uv.location)); 
                }
                DISPATCH();

                OP(SET_UPVALUE) {
                    Closure& closure = std::get<Closure>(heap[frame->closure].data);
                    Upvalue& uv = std::get<Upvalue>(heap[closure.upvalues[ARG]].data);
                    *(uv.location) = peek();
                }
                DISPATCH();

                OP(SET_UPVALUE_POP) {
                    Closure& closure = std::get<Closure>(heap[frame->closure].data);
                    Upvalue& uv = std::get<Upvalue>(heap[closure.upvalues[ARG]].data);
                    *(uv.location) = pop();
                }
                DISPATCH();

                OP(CALL_METHOD) {
                    int arg_count = ARG;
                    if (stack_size() < arg_count + 1) {
                        runtime_error(RuntimeError::StackUnderflow, "Not enough values on stack for method call.");
                        return;
                    }
                    Value name_val = peek(arg_count + 1);
                    Value callee = peek(arg_count + 2);
                    if (name_val.tag != Value::Tag::StringRef) {
                        runtime_error(RuntimeError::Type, "Expected string for method name.");
                        return;
                    }
                    
                    if (!std::holds_alternative<std::string>(heap[name_val.as_ref].data)) {
                        runtime_error(RuntimeError::Runtime, "method name not string");
                        return;
                    }
                    std::string method_name = std::get<std::string>(heap[name_val.as_ref].data);

                            switch (callee.tag) {
                        case Value::Tag::MapRef: {
                            if (callee.as_ref >= heap.size()) { runtime_error(RuntimeError::Runtime, "MapRef heap OOB"); return; }
                            if (!std::holds_alternative<MapObject>(heap[callee.as_ref].data)) { runtime_error(RuntimeError::Runtime, "callee not MapObject"); return; }
                            auto& mobj = std::get<MapObject>(heap[callee.as_ref].data);
                            auto it = mobj.entries.find(name_val);
                            bool key_found = (it != mobj.entries.end());

                            auto resolve_key = [&](Value resolved_fn) {
                                std::copy(sp - arg_count, sp, sp - arg_count - 1);
                                sp--;
                                *(sp - arg_count - 1) = resolved_fn;
                                if (resolved_fn.tag == Value::Tag::ClosureRef) {
                                    Closure& closure = std::get<Closure>(heap[resolved_fn.as_ref].data);
                                    Function& fn = std::get<Function>(heap[closure.function].data);
                                    if (fn.arity != arg_count) {
                                        runtime_error(RuntimeError::ArgumentError, fmt::format("Expected {} args, got {}.", fn.arity, arg_count));
                                        return;
                                    }
                                    sync_ip();
                                    CallFrame new_frame;
                                    new_frame.closure = resolved_fn.as_ref;
                                    new_frame.ip = 0;
                                    new_frame.stack_base = stack_size() - arg_count;
                                    if (fn.module_env != 0) {
                                        new_frame.module_swap = true;
                                        new_frame.saved_globals_idx = globals_idx;
                                        new_frame.module_env_idx = fn.module_env;
                                        global_slots = &std::get<ArrayType>(heap[fn.module_env].data);
                    globals_idx = fn.module_env;
                                    }
                                    frames[frame_count++] = new_frame;
                                    frame = &frames[frame_count - 1];
                                    sync_frame_cache(frame, fn, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
                                } else if (resolved_fn.tag == Value::Tag::NativeFuncRef) {
                                    NativeFn native = std::get<NativeFn>(heap[resolved_fn.as_ref].data);
                                    const Value* args_ptr = arg_count > 0 ? (sp - arg_count) : nullptr;
                                    ArgView args_view{args_ptr, static_cast<size_t>(arg_count)};
                                    sync_ip();
                                    Value result = native(*this, args_view);
                                    if (panicked) return;
                                    sp -= arg_count;
                                    set_top(result);
                                } else if (resolved_fn.tag == Value::Tag::StructTypeRef) {
                                    if (!std::holds_alternative<StructType>(heap[resolved_fn.as_ref].data)) {
                                        runtime_error(RuntimeError::Runtime, "resolved is not StructType");
                                        return;
                                    }
                                    StructType& type = std::get<StructType>(heap[resolved_fn.as_ref].data);
                                    if (type.native_constructor_idx != 0) {
                                        if (!std::holds_alternative<NativeFn>(heap[type.native_constructor_idx].data)) {
                                            runtime_error(RuntimeError::Runtime, "ctor not NativeFn");
                                            return;
                                        }
                                        NativeFn native = std::get<NativeFn>(heap[type.native_constructor_idx].data);
                                        const Value* args_ptr = arg_count > 0 ? (sp - arg_count) : nullptr;
                                        ArgView args_view{args_ptr, static_cast<size_t>(arg_count)};
                                        sync_ip();
                                        Value result = native(*this, args_view);
                                        if (panicked) return;
                                        sp -= arg_count;
                                        set_top(result);
                                    } else {
                                        sync_ip();
                                        if (instantiate_struct(resolved_fn.as_ref, arg_count, frame)) {
                                            frame = &frames[frame_count - 1];
                                            Function& fn_post_clos = get_func_from_frame(*frame);
                                            sync_frame_cache(frame, fn_post_clos, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
                                        }
                                    }
                                } else {
                                    runtime_error(RuntimeError::Type, "Resolved value is not callable.");
                                    return;
                                }
                            };

                            if (mobj.is_module) {
                                if (key_found) {
                                    resolve_key(it->second);
                                    if (panicked) return;
                                } else if (MapMethods::has_method(method_name)) {
                                    const Value *args_ptr = arg_count > 0 ? (sp - arg_count) : nullptr;
                                    ArgView args_view{args_ptr, static_cast<size_t>(arg_count)};
                                    sync_ip();
                                    Value result = MapMethods::dispatch(*this, callee.as_ref, method_name, args_view);
                                    if (panicked) return;
                                    sp -= (arg_count + 1);
                                    set_top(result);
                                } else {
                                    runtime_error(RuntimeError::Name, fmt::format("Map has no static method or key '{}'.", method_name));
                                    return;
                                }
                            } else {
                                if (MapMethods::has_method(method_name)) {
                                    const Value *args_ptr = arg_count > 0 ? (sp - arg_count) : nullptr;
                                    ArgView args_view{args_ptr, static_cast<size_t>(arg_count)};
                                    sync_ip();
                                    Value result = MapMethods::dispatch(*this, callee.as_ref, method_name, args_view);
                                    if (panicked) return;
                                    sp -= (arg_count + 1);
                                    set_top(result);
                                } else if (key_found) {
                                    resolve_key(it->second);
                                    if (panicked) return;
                                } else {
                                    runtime_error(RuntimeError::Name, fmt::format("Map has no static method or key '{}'.", method_name));
                                    return;
                                }
                            }
                            break;
                        }
                        case Value::Tag::NativeObjectRef: {
                            NativeObject& ud = std::get<NativeObject>(heap[callee.as_ref].data);
                            StructType& type = std::get<StructType>(heap[ud.type_idx].data);
                            auto it = type.methods.find(name_val.as_ref);
                            
                            if (it != type.methods.end()) {
                                HeapIdx method_idx = it->second;
                                Object& method_obj = heap[method_idx];
                                if (auto* native_method = std::get_if<NativeMethod>(&method_obj.data)) {
                                    const Value* args_ptr = arg_count > 0 ? (sp - arg_count) : nullptr;
                                    ArgView args_view{args_ptr, static_cast<size_t>(arg_count)};
                                    sync_ip();
                                    Value result = native_method->fn(*this, callee.as_ref, args_view);
                                    if (panicked) return;
                                    sp -= (arg_count + 1); 
                                    set_top(result);
                                } else {
                                    runtime_error(RuntimeError::Type, "Expected native method.");
                                    return;
                                }
                            } else {
                                runtime_error(RuntimeError::Name, fmt::format("Method '{}' not found on native class.", method_name));
                                return;
                            }
                            break;
                        }
                        case Value::Tag::StructTypeRef: {
                            StructType& type = std::get<StructType>(heap[callee.as_ref].data);
                            auto it = type.methods.find(name_val.as_ref);
                            
                            if (it != type.methods.end()) {
                                HeapIdx fn_idx = it->second;
                                Object& method_obj = heap[fn_idx];
                                
                                if (auto* native_method = std::get_if<NativeMethod>(&method_obj.data)) {
                                    const Value* args_ptr = arg_count > 0 ? (sp - arg_count) : nullptr;
                                    ArgView args_view{args_ptr, static_cast<size_t>(arg_count)};
                                    
                                    sync_ip();
                                    Value result = native_method->fn(*this, callee.as_ref, args_view);
                                    if (panicked) return;
                                    
                                    sp -= (arg_count + 1); 
                                    set_top(result);
                                } else {
                                    HeapIdx closure_idx = build_closure_for_call(fn_idx, frame);
                                    Value method_closure(Value::Tag::ClosureRef, closure_idx);
                                    Function& fn = std::get<Function>(heap[fn_idx].data);
                                    
                                    if (fn.arity != arg_count) {
                                        runtime_error(RuntimeError::ArgumentError, 
                                            fmt::format("Static method '{}' expected {} arguments, got {}.", 
                                            method_name, fn.arity, arg_count));
                                        return;
                                    }

                                    std::copy(sp - arg_count, sp, sp - arg_count - 1);
                                    sp--; 
                                    *(sp - arg_count - 1) = method_closure;

                                    sync_ip();
                                    CallFrame new_frame;
                                    new_frame.closure = closure_idx;
                                    new_frame.ip = 0;
                                    new_frame.stack_base = stack_size() - arg_count;
                                    if (fn.module_env != 0) {
                                        new_frame.module_swap = true;
                                        new_frame.saved_globals_idx = globals_idx;
                                        new_frame.module_env_idx = fn.module_env;
                                        global_slots = &std::get<ArrayType>(heap[fn.module_env].data);
                    globals_idx = fn.module_env;
                                    }
                                    frames[frame_count++] = new_frame;
                                    frame = &frames[frame_count - 1];
                                    sync_frame_cache(frame, fn, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
                                }
                            } else {
                                runtime_error(RuntimeError::Name, 
                                    fmt::format("Static method '{}' not found on struct '{}'.", 
                                    method_name, value_to_string(callee)));
                                return;
                            }
                            break;
                        }
                        case Value::Tag::StructRef: {
                            Struct& s = std::get<Struct>(heap[callee.as_ref].data);
                            StructType& type = std::get<StructType>(heap[s.type_idx].data);
                            auto it = type.methods.find(name_val.as_ref);
                            
                            if (it != type.methods.end()) {
                                HeapIdx fn_idx = it->second;
                                HeapIdx closure_idx = build_closure_for_call(fn_idx, frame);
                                Value method_closure(Value::Tag::ClosureRef, closure_idx);
                                Function& fn = std::get<Function>(heap[fn_idx].data);
                                stack[stack_size() - arg_count - 1] = callee;
                                stack[stack_size() - arg_count - 2] = method_closure;
                                int total_args = arg_count + 1;
                                if (fn.arity != total_args) {
                                    runtime_error(RuntimeError::ArgumentError, fmt::format("Expected {} arguments, got {}.", fn.arity, total_args));
                                    return;
                                }
                                sync_ip();
                                CallFrame new_frame;
                                new_frame.closure = closure_idx;
                                new_frame.ip = 0;
                                new_frame.stack_base = stack_size() - total_args;
                                if (fn.module_env != 0) {
                                    new_frame.module_swap = true;
                                    new_frame.saved_globals_idx = globals_idx;
                                    new_frame.module_env_idx = fn.module_env;
                                    global_slots = &std::get<ArrayType>(heap[fn.module_env].data);
                    globals_idx = fn.module_env;
                                }
                                if (frame_count == frame_capacity) [[unlikely]] {
                                    runtime_error(RuntimeError::Runtime, "Stack overflow."); 
                                    return;
                                }
                                frames[frame_count++] = new_frame;
                                frame = &frames[frame_count - 1];
                                sync_frame_cache(frame, fn, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
                            } else {
                                runtime_error(RuntimeError::Name, fmt::format("Method '{}' not found.", method_name));
                                return;
                            }
                            break;
                        }
                        case Value::Tag::CoroutineRef: {
                            std::vector<Value> args_copy(sp - arg_count, sp);
                            ArgView args_view{args_copy.data(), args_copy.size()};
                            
                            sp -= (arg_count + 2);
                            
                            sync_ip();
                            coro_switched = false;
                            Value result = CoroMethods::dispatch(*this, callee.as_ref, method_name, args_view);
                            if (panicked) return;

                            if (coro_switched) {
                                frame = &frames[frame_count - 1];
                                Function& fn_next = get_func_from_frame(*frame);
                                sync_frame_cache(frame, fn_next, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
                            } else {
                                push(result);
                            }
                            break;
                        }

                        case Value::Tag::ArrayRef:
                        case Value::Tag::StringRef:
                        case Value::Tag::BytesRef:
                        case Value::Tag::BytesBuilderRef:
                        case Value::Tag::TupleRef: {
                            const Value *args_ptr = arg_count > 0 ? (sp - arg_count) : nullptr;
                            ArgView args_view{args_ptr, static_cast<size_t>(arg_count)};
                            sync_ip();
                            Value result;
                            if (callee.tag == Value::Tag::ArrayRef) {
                                result = ArrayMethods::dispatch(*this, callee.as_ref, method_name, args_view);
                            } else if (callee.tag == Value::Tag::StringRef) {
                                result = StringMethods::dispatch(*this, callee.as_ref, method_name, args_view);
                            } else if (callee.tag == Value::Tag::BytesRef) {
                                result = BytesMethods::dispatch(*this, callee.as_ref, method_name, args_view);
                            } else if (callee.tag == Value::Tag::TupleRef) {
                                result = TupleMethods::dispatch(*this, callee.as_ref, method_name, args_view);
                            } else {
                                result = BytesBuilderMethods::dispatch(*this, callee.as_ref, method_name, args_view);
                            }
                            if (panicked) return;
                            sp -= (arg_count + 1);
                            set_top(result);
                            break;
                        }

                        default: {
                            runtime_error(RuntimeError::Type, fmt::format("Expected object with method, got {} instead", callee.tag_to_string()));
                            return;
                        }
                    }

                }
                DISPATCH();

                OP(NEW_TUPLE) {
                    const size_t tuple_count = ARG;
                    Tuple t;
                    t.count = tuple_count;
                    t.items = std::make_unique<Value[]>(tuple_count);
                    Value* base = sp - tuple_count;
                    for (size_t i = 0; i < tuple_count; ++i) {
                        t.items[i] = base[i];
                    }
                    HeapIdx idx = alloc(Object(std::move(t)));
                    sp = base;
                    push(Value(Value::Tag::TupleRef, idx));
                }
                DISPATCH();

                OP(NEW_ARRAY) {
                    int element_count = static_cast<int>(ARG);
                    ArrayType elements(element_count);

                    Value* base = sp - element_count;
                    for (int i = 0; i < element_count; i++) {
                        elements[i] = base[i];
                    }

                    HeapIdx idx = alloc(Object(std::move(elements)));
                    sp = base;
                    push(Value(Value::Tag::ArrayRef, idx));
                }
                DISPATCH();

                OP(GET_INDEX) {
                    if (stack_size() < 2) {
                        runtime_error(RuntimeError::StackUnderflow, "Stack underflow in GET_INDEX.");
                        return;
                    }

                    Value index = pop();
                    Value container = peek();
                    
                    switch (container.tag) {
                        case Value::Tag::ArrayRef: { 
                            if (index.tag != Value::Tag::Int) {
                                runtime_error(RuntimeError::Type, fmt::format("Array index must be an integer, got '{}'.", index.tag_to_string()));
                                return;
                            }
                            auto& vec = std::get<ArrayType>(heap[container.as_ref].data);
                            if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(vec.size())) {
                                runtime_error(RuntimeError::Index, fmt::format("Array index {} out of bounds for size {}.", index.as_int, vec.size()));
                                return;
                            }
                            set_top(vec[index.as_int]);
                            break;
                        }
                        case Value::Tag::TupleRef: {
                            if (index.tag != Value::Tag::Int) {
                                runtime_error(RuntimeError::Type, fmt::format("Tuple index must be an integer, got '{}'.", index.tag_to_string()));
                                return;
                            }
                            const auto& t = std::get<Tuple>(heap[container.as_ref].data);
                            if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(t.count)) {
                                runtime_error(RuntimeError::Index, fmt::format("Tuple index {} out of bounds for size {}.", index.as_int, t.count));
                                return;
                            }
                            set_top(t.items[index.as_int]);
                            break;
                        }
                        case Value::Tag::BytesRef: {
                            if (index.tag != Value::Tag::Int) {
                                runtime_error(RuntimeError::Type, "Byte index must be an integer.");
                                return;
                            }
                            const auto& vec = std::get<BytesType>(heap[container.as_ref].data);
                            if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(vec.size())) {
                                runtime_error(RuntimeError::Index, "Byte index out of bounds.");
                                return;
                            }
                            set_top(Value(static_cast<int64_t>(vec[index.as_int])));
                            break;
                        }
                        case Value::Tag::StringRef: {
                            if (index.tag != Value::Tag::Int) {
                                runtime_error(RuntimeError::Type, fmt::format("Array index must be an integer, got '{}'.", index.tag_to_string()));
                                return;
                            }
                            const auto& str = std::get<std::string>(heap[container.as_ref].data);
                            if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(str.size())) {
                                runtime_error(RuntimeError::Index, fmt::format("String index {} out of bounds for length {}.", index.as_int, str.size()));
                                return;
                            }
                            std::string char_str(1, str[index.as_int]);
                            HeapIdx char_idx = intern_string(char_str);
                            set_top(Value(Value::Tag::StringRef, char_idx));
                            break;
                        }
                        case Value::Tag::MapRef: {
                            if (!is_hashable(index)) {
                                runtime_error(RuntimeError::Type, fmt::format("Unhashable type '{}' cannot be used as a map key.", index.tag_to_string()));
                                return;
                            }
                            index = canonicalize_map_key(index);
                            auto& map = std::get<MapObject>(heap[container.as_ref].data).entries;
                            auto it = map.find(index);
                            if (it != map.end()) {
                                set_top(it->second);
                            } else {
                                sync_ip();
                                runtime_error(RuntimeError::Index, "Key not found in map.");
                                return;
                            }
                            break;
                        }
                        default: {
                            runtime_error(RuntimeError::Type, fmt::format("Cannot set index on type '{}'.", container.tag_to_string()));
                            return;
                        }
                    }
                }
                DISPATCH();

                OP(SET_INDEX) {
                    if (stack_size() < 3) {
                        runtime_error(RuntimeError::StackUnderflow, "Stack underflow in SET_INDEX.");
                        return;
                    }

                    Value value = peek(1);
                    Value index = peek(2);
                    Value container = peek(3);

                    if (container.tag == Value::Tag::ArrayRef) {
                        if (index.tag != Value::Tag::Int) {
                            runtime_error(RuntimeError::Type, fmt::format("Array index must be an integer, got '{}'.", index.tag_to_string()));
                            return;
                        }
                        auto& vec = std::get<ArrayType>(heap[container.as_ref].data);
                        if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(vec.size())) {
                            runtime_error(RuntimeError::Index, fmt::format("Array index {} out of bounds for size {}.", index.as_int, vec.size()));
                            return;
                        }
                        vec[index.as_int] = value;
                        sp -= 2;
                        set_top(value);

                    } else if (container.tag == Value::Tag::MapRef) {
                        if (!is_hashable(index)) {
                            runtime_error(RuntimeError::Type, fmt::format("Unhashable type '{}' cannot be used as a map key.", index.tag_to_string()));
                            return;
                        }
                        index = canonicalize_map_key(index);
                        auto& map = std::get<MapObject>(heap[container.as_ref].data).entries;
                        map[index] = value;
                        sp -= 2;
                        set_top(value);

                    } else {
                        runtime_error(RuntimeError::Type, fmt::format("Cannot set index on non-array/map type '{}'.", container.tag_to_string()));
                        return;
                    }
                }
                DISPATCH();

                OP(INDEX_SET_LOCAL) {
                    if (stack_size() < 2) {
                        runtime_error(RuntimeError::StackUnderflow, "Stack underflow in INDEX_SET_LOCAL.");
                        return;
                    }
                    Value& container = stack[frame->stack_base + ARG];
                    Value value = peek(1);
                    Value index = peek(2);

                    if (container.tag == Value::Tag::ArrayRef) {
                        if (index.tag != Value::Tag::Int) {
                            runtime_error(RuntimeError::Type, fmt::format("Array index must be an integer, got '{}'.", index.tag_to_string()));
                            return;
                        }
                        auto& vec = std::get<ArrayType>(heap[container.as_ref].data);
                        if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(vec.size())) {
                            runtime_error(RuntimeError::Index, fmt::format("Array index {} out of bounds for size {}.", index.as_int, vec.size()));
                            return;
                        }
                        vec[index.as_int] = value;
                        sp -= 1;
                        set_top(value);
                    } else if (container.tag == Value::Tag::MapRef) {
                        if (!is_hashable(index)) {
                            runtime_error(RuntimeError::Type, fmt::format("Unhashable type '{}' cannot be used as a map key.", index.tag_to_string()));
                            return;
                        }
                        index = canonicalize_map_key(index);
                        auto& map = std::get<MapObject>(heap[container.as_ref].data).entries;
                        map[index] = value;
                        sp -= 1;
                        set_top(value);
                    } else {
                        runtime_error(RuntimeError::Type, fmt::format("Cannot set index on non-array/map type '{}'.", container.tag_to_string()));
                        return;
                    }
                }
                DISPATCH();

                OP(INDEX_GET_LOCAL) {
                    if (stack_size() < 1) {
                        runtime_error(RuntimeError::StackUnderflow, "Stack underflow in INDEX_GET_LOCAL.");
                        return;
                    }
                    Value& container = stack[frame->stack_base + ARG];
                    Value index = pop();

                    switch (container.tag) {
                        case Value::Tag::ArrayRef: { 
                            if (index.tag != Value::Tag::Int) {
                                runtime_error(RuntimeError::Type, fmt::format("Array index must be an integer, got '{}'.", index.tag_to_string()));
                                return;
                            }
                            auto& vec = std::get<ArrayType>(heap[container.as_ref].data);
                            if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(vec.size())) {
                                runtime_error(RuntimeError::Index, fmt::format("Array index {} out of bounds for size {}.", index.as_int, vec.size()));
                                return;
                            }
                            push(vec[index.as_int]);
                            break;
                        }
                        case Value::Tag::TupleRef: {
                            if (index.tag != Value::Tag::Int) {
                                runtime_error(RuntimeError::Type, fmt::format("Tuple index must be an integer, got '{}'.", index.tag_to_string()));
                                return;
                            }
                            const auto& t = std::get<Tuple>(heap[container.as_ref].data);
                            if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(t.count)) {
                                runtime_error(RuntimeError::Index, fmt::format("Tuple index {} out of bounds for size {}.", index.as_int, t.count));
                                return;
                            }
                            push(t.items[index.as_int]);
                            break;
                        }
                        case Value::Tag::BytesRef: {
                            if (index.tag != Value::Tag::Int) {
                                runtime_error(RuntimeError::Type, "Byte index must be an integer.");
                                return;
                            }
                            const auto& vec = std::get<BytesType>(heap[container.as_ref].data);
                            if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(vec.size())) {
                                runtime_error(RuntimeError::Index, "Byte index out of bounds.");
                                return;
                            }
                            push(Value(static_cast<int64_t>(vec[index.as_int])));
                            break;
                        }
                        case Value::Tag::StringRef: {
                            if (index.tag != Value::Tag::Int) {
                                runtime_error(RuntimeError::Type, fmt::format("Array index must be an integer, got '{}'.", index.tag_to_string()));
                                return;
                            }
                            const auto& str = std::get<std::string>(heap[container.as_ref].data);
                            if (index.as_int < 0 || index.as_int >= static_cast<int64_t>(str.size())) {
                                runtime_error(RuntimeError::Index, fmt::format("String index {} out of bounds for length {}.", index.as_int, str.size()));
                                return;
                            }
                            std::string char_str(1, str[index.as_int]);
                            HeapIdx char_idx = intern_string(char_str);
                            push(Value(Value::Tag::StringRef, char_idx));
                            break;
                        }
                        case Value::Tag::MapRef: {
                            if (!is_hashable(index)) {
                                runtime_error(RuntimeError::Type, fmt::format("Unhashable type '{}' cannot be used as a map key.", index.tag_to_string()));
                                return;
                            }
                            index = canonicalize_map_key(index);
                            auto& map = std::get<MapObject>(heap[container.as_ref].data).entries;
                            auto it = map.find(index);
                            if (it != map.end()) {
                                push(it->second);
                            } else {
                                sync_ip();
                                runtime_error(RuntimeError::Index, "Key not found in map.");
                                return;
                            }
                            break;
                        }
                        default: {
                            runtime_error(RuntimeError::Type, fmt::format("Cannot get index on type '{}'.", container.tag_to_string()));
                            return;
                        }
                    }
                }
                DISPATCH();

                OP(JUMP_IF_FALSE) {
                    if (!is_truthy(peek())) {
                        ip += ARG;
                    }
                }
                DISPATCH();

                OP(JUMP_IF_TRUE) {
                    if (is_truthy(peek()))  {
                        ip += ARG;
                    }
                }
                DISPATCH();

                OP(POP_JUMP_IF_FALSE) {
                    if (!is_truthy(pop())) {
                        ip += ARG;
                    }
                }
                DISPATCH();

                OP(POP_JUMP_IF_TRUE) {
                    if (is_truthy(pop())) {
                        ip += ARG;
                    }
                }
                DISPATCH();

                OP(NOT) {
                    Value val = pop();
                    push(Value(!is_truthy(val)));
                }
                DISPATCH();

                OP(NEG) {
                    if (sp == stack) {
                        runtime_error(RuntimeError::StackUnderflow, "Stack underflow in unary minus.");
                        return;
                    }   
                    Value val = peek();
                    switch (val.tag) {
                        case Value::Tag::Int: set_top(Value(-val.as_int)); break;
                        case Value::Tag::Float: set_top(Value(-val.as_float)); break;
                        default:
                            runtime_error(RuntimeError::Type, fmt::format("Cannot negate type '{}'.", val.tag_to_string()));
                            return;
                    }
                }
                DISPATCH();

                OP(JUMP) {
                    ip += ARG;
                }
                DISPATCH();

                OP(LOOP) {
                    ip -= ARG;
                }
                DISPATCH();

                OP(NEW_RANGE) {
                    Value end = pop();
                    Value start = peek();

                    if (start.tag != Value::Tag::Int || end.tag != Value::Tag::Int) {
                        sync_ip();
                        runtime_error(RuntimeError::Type, "Range boundaries must be integers.");
                        return;
                    }

                    HeapIdx idx = alloc(Object(Range{start.as_int, end.as_int}));
                    set_top(Value(Value::Tag::RangeRef, idx));
                }
                DISPATCH(); 

                OP(GET_ITER) {
                    Value container = peek();
                    Iterator::Kind kind;
                    switch (container.tag) {
                        case Value::Tag::ArrayRef:  kind = Iterator::Kind::Array; break;
                        case Value::Tag::StringRef: kind = Iterator::Kind::String; break;
                        case Value::Tag::RangeRef:  kind = Iterator::Kind::Range; break;
                        case Value::Tag::BytesRef:  kind = Iterator::Kind::Bytes; break;
                        default: {
                            sync_ip();
                            runtime_error(RuntimeError::Type, "Object is not iterable");
                            return;
                        }
                    }
                    HeapIdx idx = alloc(Object(Iterator{container, 0, kind}));
                    set_top(Value(Value::Tag::IteratorRef, idx)); // Replace the container
                }
                DISPATCH();

                OP(FOR_ITER) {
                    Value iter_val = peek();
                    Iterator& iter = std::get<Iterator>(get_heap_object(iter_val.as_ref).data);
                    Object& container_obj = get_heap_object(iter.container.as_ref);

                    switch (iter.kind) {
                        case Iterator::Kind::Array: {
                            auto* array_ptr = std::get_if<ArrayType>(&container_obj.data);
                            if (array_ptr && iter.index < array_ptr->size()) {
                                push((*array_ptr)[iter.index++]);
                            } else {
                                ip += ARG;
                            }
                            break;
                        }
                        case Iterator::Kind::String: {
                            auto* string_ptr = std::get_if<std::string>(&container_obj.data);
                            if (string_ptr && iter.index < string_ptr->size()) {
                                std::string char_str(1, (*string_ptr)[iter.index++]);
                                HeapIdx char_idx = intern_string(char_str);
                                push(Value(Value::Tag::StringRef, char_idx));
                            } else {
                                ip += ARG;
                            }
                            break;
                        }
                        case Iterator::Kind::Range: {
                            auto* range_ptr = std::get_if<Range>(&container_obj.data);
                            if (range_ptr) {
                                int64_t current = range_ptr->start + iter.index;
                                if (current < range_ptr->end) {
                                    push(Value(current));
                                    iter.index++;
                                } else {
                                    ip += ARG;
                                }
                            } else {
                                ip += ARG;
                            }
                            break;
                        }
                        case Iterator::Kind::Bytes: {
                            auto* bytes_ptr = std::get_if<BytesType>(&container_obj.data);
                            if (bytes_ptr && iter.index < bytes_ptr->size()) {
                                push(Value(static_cast<int64_t>((*bytes_ptr)[iter.index++])));
                            } else {
                                ip += ARG;
                            }
                            break;
                        }
                    }
                }
                DISPATCH();

                OP(GET_FIELD) {
                    HeapIdx field_id = ARG;
                    Value obj_val = pop();

                    if (obj_val.tag == Value::Tag::MapRef) {
                        auto& map = std::get<MapObject>(heap[obj_val.as_ref].data).entries;
                        Value key(Value::Tag::StringRef, field_id);
                        auto it = map.find(key);
                        if (it != map.end()) {
                            push(it->second);
                        } else {
                            push(Value()); 
                        }
                    }
else if (obj_val.tag == Value::Tag::NativeObjectRef) {
                        NativeObject& ud = std::get<NativeObject>(heap[obj_val.as_ref].data);
                        StructType& type = std::get<StructType>(heap[ud.type_idx].data);

                        auto it = type.getters.find(field_id);
                        if (it != type.getters.end()) {
                            HeapIdx getter_idx = it->second;
                            if (!std::holds_alternative<NativeMethod>(heap[getter_idx].data)) {
                                runtime_error(RuntimeError::Runtime, "getter not NativeMethod");
                                return;
                            }
                            NativeMethod& method = std::get<NativeMethod>(heap[getter_idx].data);
                            sync_ip();
                            Value result = method.fn(*this, obj_val.as_ref, ArgView{nullptr, 0});
                            if (panicked) return;
                            push(result);
                        } else {
                            std::string field_name = std::get<std::string>(heap[field_id].data);
                            runtime_error(RuntimeError::Name, fmt::format("Native class has no property '{}'.", field_name));
                            return;
                        }
                    } else {
                        if (obj_val.tag != Value::Tag::StructRef) {
                            sync_ip();
                            runtime_error(RuntimeError::Type, "Only structs have fields.");
                            return;
                        }
                        Struct& s = std::get<Struct>(heap[obj_val.as_ref].data);

                        const size_t site = static_cast<size_t>((ip - 1) - instr_data);
                        FieldIC& ic = cur_chunk->field_ic[site];

                        if (ic.type_idx == s.type_idx) {
                            push(s.fields[ic.offset]);
                        } else {
                            StructType& type = std::get<StructType>(heap[s.type_idx].data);
                            size_t offset = type.get_offset(field_id);
                            if (offset == size_t(-1)) {
                                sync_ip();
                                runtime_error(RuntimeError::Name, "Struct has no field with name.");
                                return;
                            }
                            ic.type_idx = s.type_idx;
                            ic.offset = offset;
                            push(s.fields[offset]);
                        }
                    }
                }
                DISPATCH();

                OP(SET_FIELD) {
                    HeapIdx field_id = ARG;
                    Value val = pop();
                    Value obj_val = pop();

                    if (obj_val.tag == Value::Tag::MapRef) {
                        auto& map = std::get<MapObject>(heap[obj_val.as_ref].data).entries;
                        map[Value(Value::Tag::StringRef, field_id)] = val;
                        push(val);
                    } else if (obj_val.tag == Value::Tag::NativeObjectRef) {
                        NativeObject& ud = std::get<NativeObject>(heap[obj_val.as_ref].data);
                        StructType& type = std::get<StructType>(heap[ud.type_idx].data);
                        auto it = type.setters.find(field_id);
                        
                        if (it != type.setters.end()) {
                            HeapIdx method_idx = it->second;
                            NativeMethod& method = std::get<NativeMethod>(heap[method_idx].data);
                            sync_ip();
                            ArgView args_view{&val, 1};
                            method.fn(*this, obj_val.as_ref, args_view);
                            if (panicked) return;
                            push(val);
                        } else {
                            std::string field_name = std::get<std::string>(heap[field_id].data);
                            runtime_error(RuntimeError::Name, fmt::format("Native class has no writable property '{}'.", field_name));
                            return;
                        }
                    } else {
                        if (obj_val.tag != Value::Tag::StructRef) {
                            sync_ip();
                            runtime_error(RuntimeError::Type, "Only structs have fields.");
                            return;
                        }
                        Struct& s = std::get<Struct>(heap[obj_val.as_ref].data);

                        const size_t site = static_cast<size_t>((ip - 1) - instr_data);
                        FieldIC& ic = cur_chunk->field_ic[site];

                        if (ic.type_idx == s.type_idx) {
                            s.fields[ic.offset] = val;
                            push(val);
                        } else {
                            StructType& type = std::get<StructType>(heap[s.type_idx].data);
                            size_t offset = type.get_offset(field_id);
                            if (offset == size_t(-1)) {
                                sync_ip();
                                runtime_error(RuntimeError::Name, "Struct has no field with that name.");
                                return;
                            }
                            ic.type_idx = s.type_idx;
                            ic.offset = offset;
                            s.fields[offset] = val;
                            push(val);
                        }
                    }
                }
                DISPATCH();

                OP(NEW_MAP) {
                int pair_count = static_cast<int>(ARG);
                MapType map;
                
                for (int i = 0; i < pair_count; i++) {
                    int offset = (pair_count - i) * 2;
                    
                    Value key = peek(offset);
                    Value val = peek(offset - 1);
                    
                    if (!is_hashable(key)) {
                        sync_ip();
                        runtime_error(RuntimeError::Type, fmt::format("Unhashable type '{}' cannot be used as a map key.", key.tag_to_string()));
                        return;
                    }
                    map[canonicalize_map_key(key)] = val;
                }
                
                HeapIdx idx = alloc(Object(std::move(map)));
                
                sp -= (pair_count * 2);
                push(Value(Value::Tag::MapRef, idx));
            }
                DISPATCH();

                OP(CALL_KW) {
                    int pair_count = ARG;
                    
                    if (stack_size() < pair_count * 2 + 1) { 
                        runtime_error(RuntimeError::StackUnderflow, "Stack underflow in CALL_KW."); 
                        return;
                    }
                    
                    Value callee = peek(pair_count * 2 + 1);
                    if (callee.tag != Value::Tag::StructTypeRef) {
                        runtime_error(RuntimeError::Type, "Keyword arguments only supported for struct instantiation."); 
                        return;
                    }
                    
                    StructType& type = std::get<StructType>(heap[callee.as_ref].data);
                    
                    HeapIdx fn_idx = type.special_methods[static_cast<size_t>(SpecialMethod::Init)];
                    bool has_init = (fn_idx != 0);

                    size_t field_count = std::get<StructType>(heap[callee.as_ref].data).field_names.size();
                    Struct instance;
                    instance.type_idx = callee.as_ref;
                    instance.fields.resize(field_count, Value());

                    HeapIdx idx = alloc(Object(instance));
                    Value instance_val(Value::Tag::StructRef, idx);
                    Struct& s = std::get<Struct>(get_heap_object(idx).data);
                    for (int i = 0; i < pair_count; i++) {
                        Value val = pop();
                        Value key = pop();
                        const std::string& field_name = std::get<std::string>(heap[key.as_ref].data);
                        if (!field_name.empty() && field_name[0] == '_') {
                            runtime_error(RuntimeError::ArgumentError, fmt::format("Cannot initialize private field '{}' via named constructor.", field_name));
                            return;
                        }

                        size_t offset = type.get_offset(key.as_ref);
                        if (offset == size_t(-1)) {
                            runtime_error(RuntimeError::Name, "Invalid field name passed in named constructor."); 
                            return;
                        }
                        s.fields[offset] = val;
                    }

                    set_top(instance_val);
                    
                    if (has_init) {
                        Function& fn = std::get<Function>(heap[fn_idx].data);
                        if (fn.arity != 1) { 
                            runtime_error(RuntimeError::ArgumentError, "_init must take 0 arguments when using named initialization."); 
                            return;
                        }
                        
                        HeapIdx closure_idx = build_closure_for_call(fn_idx, frame);
                        Value init_clos(Value::Tag::ClosureRef, closure_idx);
                        Function& fn_post_clos = std::get<Function>(heap[fn_idx].data);
                        
                        push(instance_val); 
                        
                        sync_ip();
                        CallFrame new_frame;
                        new_frame.closure = closure_idx;
                        new_frame.ip = 0;
                        new_frame.stack_base = stack_size() - 1;
                        frames[frame_count++] = new_frame;
                        frame = &frames[frame_count - 1];
                        sync_frame_cache(frame, fn_post_clos, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
                    }
                }
                DISPATCH();

                OP(YIELD) {
                    Value yield_val = pop();

                    Coroutine& current = std::get<Coroutine>(heap[active_coroutine_idx].data);
                    if (current.caller_idx == 0) {
                        runtime_error(RuntimeError::Runtime, "Cannot yield from the root coro (or no caller context).");
                        return;
                    }

                    HeapIdx target_idx = current.caller_idx;
                    Coroutine& target = std::get<Coroutine>(heap[target_idx].data);

                    sync_ip();
                    this->save_coroutine_state(current);
                    current.state = Coroutine::State::Suspended;

                    current.caller_idx = 0;

                    this->load_coroutine_state(target);

                    push(yield_val);

                    active_coroutine_idx = target_idx;

                    frame = &frames[frame_count - 1];
                    Function& fn_next = get_func_from_frame(*frame);
                    sync_frame_cache(frame, fn_next, instr_data, ip, ip_end, const_pool, const_pool_size, cur_chunk);
                }
                DISPATCH();

                OP(HALT) {
                    if (sp > stack) {
                        last_result = peek();
                    } else {
                        last_result = Value();
                    }
                    return;
                }

                OP(APPEND) {
                    Value v = pop();
                    Value& arr_val = stack[frame->stack_base + ARG];
                    if (arr_val.tag != Value::Tag::ArrayRef) {
                        sync_ip();
                        runtime_error(RuntimeError::Type, "APPEND target is not an array.");
                        return;
                    }
                    std::get<ArrayType>(heap[arr_val.as_ref].data).push_back(v);
                }
                DISPATCH();

                OP(JUMP_IF_NOT_ARRAY) {
                    Value top = peek();
                    if (top.tag != Value::Tag::ArrayRef) {
                        ip += ARG;
                    }
                }
                DISPATCH();

                OP(CLOSE_UPVALUES) {
                    close_upvalues(&stack[frame->stack_base + ARG]);
                }
                DISPATCH();

                OP(Invalid) {
                    sync_ip();
                    runtime_error(RuntimeError::Runtime, "Corrupted bytecode: invalid opcode.");
                    return;
                }

#ifndef PYLE_USE_COMPUTED_GOTO
                default:
                    sync_ip();
                    runtime_error(RuntimeError::Runtime, "Unsupported opcode.");
                    return;
            }
        }
#endif
    }

    
    int VM::declare_global(HeapIdx name_idx) {
        auto it = global_slot_map.find(name_idx);
        if (it != global_slot_map.end()) return it->second;

        int slot = static_cast<int>(global_slot_map.size());
        global_slots->push_back(Value());
        global_slot_map[name_idx] = slot;
        return slot;
    }

    void VM::define_native(const std::string &name, NativeFn function) {
        HeapIdx name_idx = intern_string(name);
        HeapIdx fn_idx = alloc_permanent(Object(function));

        Value fn_val(Value::Tag::NativeFuncRef, fn_idx);
        int slot = declare_global(name_idx);

        (*global_slots)[slot] = fn_val;
    }


#undef BINARY_OP
}
