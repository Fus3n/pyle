#include "pyle/std/std_array.hpp"
#include "pyle/value.hpp"
#include "pyle/vm.hpp"
#include <algorithm>
#include <fmt/format.h>

namespace pyle::ArrayMethods {

    static inline bool is_callable(const Value& v) {
        return v.tag == Value::Tag::ClosureRef || v.tag == Value::Tag::FuncRef;
    }

    static bool values_equal(VM& vm, const Value& a, const Value& b) {
        if (a.tag == Value::Tag::StringRef && b.tag == Value::Tag::StringRef && a.as_ref != b.as_ref) {
            return std::get<std::string>(vm.get_heap_object(a.as_ref).data) ==
                   std::get<std::string>(vm.get_heap_object(b.as_ref).data);
        }
        return a == b;
    }

    Value append(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() == 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.append() expects at least 1 argument.");
            return Value();
        }

        Object& obj = vm.get_heap_object(obj_idx);
        auto& vec = std::get<ArrayType>(obj.data);

        vec.reserve(vec.size() + args.size());
        for (const Value& v : args) {
            vec.push_back(v);
        }

        return Value();
    }

    Value size(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.size() takes 0 arguments.");
            return Value();
        }

        Object& obj = vm.get_heap_object(obj_idx);
        auto& vec = std::get<ArrayType>(obj.data);

        return Value(static_cast<int64_t>(vec.size()));
    }

    Value pop(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() > 1 || (args.size() == 1 && args[0].tag != Value::Tag::Int)) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.pop() takes an optional integer count.");
            return Value();
        }

        Object& obj = vm.get_heap_object(obj_idx);
        auto& vec = std::get<ArrayType>(obj.data);

        if (args.size() == 0) {
            if (vec.empty()) {
                vm.runtime_error(RuntimeError::Index, "array.pop() called on empty array.");
                return Value();
            }
            Value val = vec.back();
            vec.pop_back();
            return val;
        }

        int64_t n = args[0].as_int;
        if (n < 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.pop() count cannot be negative.");
            return Value();
        }
        const size_t take = std::min(static_cast<size_t>(n), vec.size());
        ArrayType tail(vec.end() - take, vec.end());
        vec.erase(vec.end() - take, vec.end());
        HeapIdx arr_idx = vm.alloc(Object(std::move(tail)));
        return Value(Value::Tag::ArrayRef, arr_idx);
    }

    Value reverse(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.reverse() takes 0 arguments.");
            return Value();
        }

        Object& obj = vm.get_heap_object(obj_idx);
        auto& vec = std::get<ArrayType>(obj.data);

        std::reverse(vec.begin(), vec.end());
        return Value();
    }

    Value slice(VM& vm, HeapIdx obj_idx, ArgView args) {
        int64_t start, end;

        if (args.size() == 1 && args[0].tag == Value::Tag::RangeRef) {
            const auto& range = vm.get_heap_object<Range>(args[0].as_ref);
            start = range.start;
            end = range.end;
        } else if (args.size() == 2 && args[0].tag == Value::Tag::Int && args[1].tag == Value::Tag::Int) {
            start = args[0].as_int;
            end = args[1].as_int;
        } else {
            vm.runtime_error(RuntimeError::ArgumentError, "array.slice() expects either 2 integers (start, end) or 1 range.");
            return Value();
        }

        const auto& arr = vm.get_heap_object<ArrayType>(obj_idx);

        if (start < 0) start = 0;
        if (end > static_cast<int64_t>(arr.size())) end = arr.size();

        ArrayType sub_arr;
        if (start < end) {
            sub_arr.assign(arr.begin() + start, arr.begin() + end);
        }

        HeapIdx arr_idx = vm.alloc(Object(std::move(sub_arr)));
        return Value(Value::Tag::ArrayRef, arr_idx);
    }

    Value clear(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.clear() expects 0 arguments.");
            return Value();
        }

        auto& arr = vm.get_heap_object<ArrayType>(obj_idx);
        arr.clear();
        return Value();
    }

    Value reserve(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || args[0].tag != Value::Tag::Int) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.reserve() expects 1 integer argument.");
            return Value();
        }
        int64_t cap = args[0].as_int;
        if (cap < 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "Capacity cannot be negative.");
            return Value();
        }
        
        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        vec.reserve(static_cast<size_t>(cap));
        return Value();
    }

    Value resize(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() < 1 || args.size() > 2 || args[0].tag != Value::Tag::Int) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.resize() expects (size) and an optional default value.");
            return Value();
        }
        int64_t new_size = args[0].as_int;
        if (new_size < 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "Size cannot be negative.");
            return Value();
        }
        
        Value fill_val = (args.size() == 2) ? args[1] : Value(); 
        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        
        vec.resize(static_cast<size_t>(new_size), fill_val);
        return Value();
    }

    Value map(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 ||
            (args[0].tag != Value::Tag::ClosureRef && args[0].tag != Value::Tag::FuncRef)) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.map() expects exactly 1 function argument.");
            return Value();
        }
        const Value fn = args[0];

        HeapIdx arr_idx = vm.alloc(Object(ArrayType{}));
        GCRoot guard(vm, arr_idx, Value::Tag::ArrayRef);
        auto& out = std::get<ArrayType>(vm.get_heap_object(arr_idx).data);

        auto& vec = std::get<ArrayType>(vm.get_heap_object(obj_idx).data);
        const size_t count = vec.size();
        out.reserve(count);
        for (size_t i = 0; i < count && i < vec.size(); ++i) {
            Value mapped = vm.call_func1(fn, vec[i]);
            if (vm.is_panicked()) {
                return Value();
            }
            out.push_back(mapped);
        }
        return Value(Value::Tag::ArrayRef, arr_idx);
    }

    Value filter(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 ||
            (args[0].tag != Value::Tag::ClosureRef && args[0].tag != Value::Tag::FuncRef)) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.filter() expects exactly 1 function argument.");
            return Value();
        }
        const Value fn = args[0];

        HeapIdx arr_idx = vm.alloc(Object(ArrayType{}));
        GCRoot guard(vm, arr_idx, Value::Tag::ArrayRef);
        auto& out = std::get<ArrayType>(vm.get_heap_object(arr_idx).data);

        auto& vec = std::get<ArrayType>(vm.get_heap_object(obj_idx).data);
        const size_t count = vec.size();
        for (size_t i = 0; i < count && i < vec.size(); ++i) {
            Value keep = vm.call_func1(fn, vec[i]);
            if (vm.is_panicked()) {
                return Value();
            }
            if (vm.is_truthy(keep)) {
                out.push_back(vec[i]);
            }
        }
        return Value(Value::Tag::ArrayRef, arr_idx);
    }

    Value find(VM& vm, HeapIdx obj_idx, ArgView args) {        if (args.size() != 1 ||
            (args[0].tag != Value::Tag::ClosureRef && args[0].tag != Value::Tag::FuncRef)) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.find() expects exactly 1 function argument.");
            return Value();
        }
        const Value fn = args[0];

        auto& vec = std::get<ArrayType>(vm.get_heap_object(obj_idx).data);
        const size_t count = vec.size();
        for (size_t i = 0; i < count && i < vec.size(); ++i) {
            Value matched = vm.call_func1(fn, vec[i]);
            if (vm.is_panicked()) {
                return Value();
            }
            if (vm.is_truthy(matched)) {
                return vec[i];
            }
        }
        return Value();
    }

    Value index_of(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() < 1 || args.size() > 2 ||
            (args.size() == 2 && args[1].tag != Value::Tag::Int)) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.index_of() expects (value, start: int?).");
            return Value();
        }

        const auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        const Value& target = args[0];
        size_t start = 0;
        if (args.size() == 2) {
            int64_t s = args[1].as_int;
            if (s < 0) s = 0;
            if (s > static_cast<int64_t>(vec.size())) return Value();
            start = static_cast<size_t>(s);
        }
        for (size_t i = start; i < vec.size(); ++i) {
            if (values_equal(vm, vec[i], target)) {
                return Value(static_cast<int64_t>(i));
            }
        }
        return Value();
    }

    Value last_index_of(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.last_index_of() expects exactly 1 argument.");
            return Value();
        }

        const auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        const Value& target = args[0];
        for (size_t i = vec.size(); i-- > 0;) {
            if (values_equal(vm, vec[i], target)) {
                return Value(static_cast<int64_t>(i));
            }
        }
        return Value();
    }

    Value copy(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.copy() expects 0 arguments.");
            return Value();
        }

        const auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        ArrayType out(vec);
        HeapIdx arr_idx = vm.alloc(Object(std::move(out)));
        return Value(Value::Tag::ArrayRef, arr_idx);
    }

    Value to_tuple(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.to_tuple() expects 0 arguments.");
            return Value();
        }

        const auto& vec = vm.get_heap_object<ArrayType>(obj_idx);

        Tuple t;
        t.count = vec.size();
        t.items = std::make_unique<Value[]>(vec.empty() ? 1 : vec.size());
        for (size_t i = 0; i < vec.size(); ++i) {
            t.items[i] = vec[i];
        }
        HeapIdx idx = vm.alloc(Object(std::move(t)));
        return Value(Value::Tag::TupleRef, idx);
    }

    Value count(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || !is_callable(args[0])) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.count() expects exactly 1 function argument.");
            return Value();
        }
        const Value fn = args[0];

        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        const size_t size = vec.size();
        int64_t hits = 0;
        for (size_t i = 0; i < size && i < vec.size(); ++i) {
            Value r = vm.call_func1(fn, vec[i]);
            if (vm.is_panicked()) {
                return Value();
            }
            if (vm.is_truthy(r)) {
                ++hits;
            }
        }
        return Value(hits);
    }

    Value unique(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.unique() expects 0 arguments.");
            return Value();
        }

        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);

        ArrayType out;
        out.reserve(vec.size());
        ankerl::unordered_dense::set<Value, ValueHash, ValueEqual> seen;
        seen.reserve(vec.size());
        for (const Value& v : vec) {
            if (!vm.is_hashable(v)) {
                bool found = false;
                for (const Value& e : out) {
                    if (values_equal(vm, e, v)) { found = true; break; }
                }
                if (!found) out.push_back(v);
                continue;
            }
            if (seen.insert(vm.canonicalize_map_key(v)).second) {
                out.push_back(v);
            }
        }

        HeapIdx arr_idx = vm.alloc(Object(std::move(out)));
        return Value(Value::Tag::ArrayRef, arr_idx);
    }

    static void flatten_into(VM& vm, const ArrayType& src, int64_t depth, ArrayType& out) {
        for (const Value& v : src) {
            if (v.tag == Value::Tag::ArrayRef && depth != 0) {
                auto& nested = vm.get_heap_object<ArrayType>(v.as_ref);
                flatten_into(vm, nested, depth - 1, out);
            } else {
                out.push_back(v);
            }
        }
    }

    Value flatten(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() > 1 || (args.size() == 1 && args[0].tag != Value::Tag::Int)) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.flatten() expects an optional integer depth.");
            return Value();
        }
        int64_t depth = -1;
        if (args.size() == 1) {
            int64_t d = args[0].as_int;
            if (d < 0) {
                vm.runtime_error(RuntimeError::ArgumentError, "array.flatten() depth cannot be negative.");
                return Value();
            }
            depth = d;
        }

        const auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        ArrayType out;
        out.reserve(vec.size());
        flatten_into(vm, vec, depth, out);
        HeapIdx arr_idx = vm.alloc(Object(std::move(out)));
        return Value(Value::Tag::ArrayRef, arr_idx);
    }

    Value first(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.first() expects 0 arguments.");
            return Value();
        }
        const auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        if (vec.empty()) {
            vm.runtime_error(RuntimeError::Index, "array.first() called on empty array.");
            return Value();
        }
        return vec.front();
    }

    Value last(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.last() expects 0 arguments.");
            return Value();
        }
        const auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        if (vec.empty()) {
            vm.runtime_error(RuntimeError::Index, "array.last() called on empty array.");
            return Value();
        }
        return vec.back();
    }

    Value swap(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 2 || args[0].tag != Value::Tag::Int || args[1].tag != Value::Tag::Int) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.swap() expects (i: int, j: int).");
            return Value();
        }
        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        int64_t i = args[0].as_int;
        int64_t j = args[1].as_int;
        const int64_t n = static_cast<int64_t>(vec.size());
        if (i < 0 || i >= n || j < 0 || j >= n) {
            vm.runtime_error(RuntimeError::Index, fmt::format("array.swap() index out of bounds for size {}.", n));
            return Value();
        }
        if (i != j) std::swap(vec[static_cast<size_t>(i)], vec[static_cast<size_t>(j)]);
        return Value();
    }

    Value sum(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.sum() expects 0 arguments.");
            return Value();
        }
        const auto& vec = vm.get_heap_object<ArrayType>(obj_idx);

        int64_t int_sum = 0;
        double float_sum = 0.0;
        bool seen_float = false;
        for (const Value& v : vec) {
            if (v.tag == Value::Tag::Int) {
                int_sum += v.as_int;
            } else if (v.tag == Value::Tag::Float) {
                if (!seen_float) {
                    seen_float = true;
                    float_sum = static_cast<double>(int_sum);
                }
                float_sum += v.as_float;
            } else {
                vm.runtime_error(RuntimeError::Type, fmt::format("array.sum() expected a number, got '{}'.", v.tag_to_string()));
                return Value();
            }
        }
        return seen_float ? Value(float_sum) : Value(int_sum);
    }

    static Value numeric_extreme(VM& vm, HeapIdx obj_idx, ArgView args, bool want_max) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array min/max expect 0 arguments.");
            return Value();
        }
        const auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        if (vec.empty()) {
            vm.runtime_error(RuntimeError::ArgumentError, "array min/max on an empty array.");
            return Value();
        }

        bool all_int = true;
        int64_t int_best = 0;
        double double_best = 0.0;
        bool have_best = false;
        for (const Value& v : vec) {
            if (v.tag == Value::Tag::Int) {
                const int64_t i = v.as_int;
                const double d = static_cast<double>(i);
                if (!have_best) { int_best = i; double_best = d; have_best = true; continue; }
                if (want_max ? d > double_best : d < double_best) double_best = d;
                if (want_max ? i > int_best : i < int_best) int_best = i;
            } else if (v.tag == Value::Tag::Float) {
                all_int = false;
                const double d = v.as_float;
                if (!have_best) { double_best = d; have_best = true; continue; }
                if (want_max ? d > double_best : d < double_best) double_best = d;
            } else {
                vm.runtime_error(RuntimeError::Type, fmt::format("array min/max expected a number, got '{}'.", v.tag_to_string()));
                return Value();
            }
        }
        return all_int ? Value(int_best) : Value(double_best);
    }

    Value min(VM& vm, HeapIdx obj_idx, ArgView args) {
        return numeric_extreme(vm, obj_idx, args, false);
    }

    Value max(VM& vm, HeapIdx obj_idx, ArgView args) {
        return numeric_extreme(vm, obj_idx, args, true);
    }

    Value contains(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.contains() expects exactly 1 argument.");
            return Value();
        }

        const auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        const Value& target = args[0];
        for (size_t i = 0; i < vec.size(); ++i) {
            if (values_equal(vm, vec[i], target)) {
                return Value(true);
            }
        }
        return Value(false);
    }

    Value insert(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 2 || args[0].tag != Value::Tag::Int) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.insert() expects (index: int, value).");
            return Value();
        }

        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        int64_t index = args[0].as_int;
        if (index < 0 || index > static_cast<int64_t>(vec.size())) {
            vm.runtime_error(RuntimeError::Index, fmt::format("array.insert() index {} out of bounds for size {}.", index, vec.size()));
            return Value();
        }
        vec.insert(vec.begin() + index, args[1]);
        return Value();
    }

    Value remove(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || args[0].tag != Value::Tag::Int) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.remove() expects (index: int).");
            return Value();
        }

        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        int64_t index = args[0].as_int;
        if (index < 0 || index >= static_cast<int64_t>(vec.size())) {
            vm.runtime_error(RuntimeError::Index, fmt::format("array.remove() index {} out of bounds for size {}.", index, vec.size()));
            return Value();
        }
        Value removed = vec[static_cast<size_t>(index)];
        vec.erase(vec.begin() + index);
        return removed;
    }

    Value extend(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || args[0].tag != Value::Tag::ArrayRef) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.extend() expects exactly 1 array argument.");
            return Value();
        }

        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        const HeapIdx other_idx = args[0].as_ref;
        if (other_idx == obj_idx) {
            const size_t n = vec.size();
            vec.reserve(n * 2);
            for (size_t i = 0; i < n; ++i) {
                vec.push_back(vec[i]);
            }
            return Value();
        }
        auto& other = vm.get_heap_object<ArrayType>(other_idx);
        vec.insert(vec.end(), other.begin(), other.end());
        return Value();
    }

    Value sort(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() > 1 || (args.size() == 1 && !is_callable(args[0]))) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.sort() expects an optional comparator function.");
            return Value();
        }
        const bool has_cmp = args.size() == 1;
        const Value cmp = has_cmp ? args[0] : Value();

        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        const size_t count = vec.size();
        if (count < 2) {
            return Value();
        }

        bool comparator_failed = false;
        GCRootRange elements_root(vm, vec.data(), vec.data() + vec.size());

        std::sort(vec.begin(), vec.end(), [&](const Value& a, const Value& b) {
            if (comparator_failed) return false;
            if (has_cmp) {
                Value call_args[2] = {a, b};
                Value r = vm.call_func_n(cmp, call_args, 2);
                if (vm.is_panicked()) {
                    comparator_failed = true;
                    return false;
                }
                return vm.is_truthy(r);
            }
            if (a.tag == Value::Tag::Int && b.tag == Value::Tag::Int) return a.as_int < b.as_int;
            if ((a.tag == Value::Tag::Int || a.tag == Value::Tag::Float) &&
                (b.tag == Value::Tag::Int || b.tag == Value::Tag::Float)) {
                double da = (a.tag == Value::Tag::Int) ? static_cast<double>(a.as_int) : a.as_float;
                double db = (b.tag == Value::Tag::Int) ? static_cast<double>(b.as_int) : b.as_float;
                return da < db;
            }
            if (a.tag == Value::Tag::StringRef && b.tag == Value::Tag::StringRef) {
                return std::get<std::string>(vm.get_heap_object(a.as_ref).data) <
                       std::get<std::string>(vm.get_heap_object(b.as_ref).data);
            }
            comparator_failed = true;
            vm.runtime_error(RuntimeError::Type, fmt::format(
                "array.sort() default comparison does not support types '{}' and '{}'; pass a comparator.",
                a.tag_to_string(), b.tag_to_string()));
            return false;
        });

        return Value();
    }

    Value reduce(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() < 1 || args.size() > 2 || !is_callable(args[0])) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.reduce() expects (fn, initial?) with fn(accumulator, element).");
            return Value();
        }
        const Value fn = args[0];
        const bool has_init = args.size() == 2;

        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        const size_t count = vec.size();
        if (!has_init && count == 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.reduce() on an empty array requires an initial value.");
            return Value();
        }

        size_t i = 0;
        Value acc = has_init ? args[1] : vec[0];
        if (!has_init) i = 1;

        for (; i < count && i < vec.size(); ++i) {
            Value call_args[2] = {acc, vec[i]};
            Value next = vm.call_func_n(fn, call_args, 2);
            if (vm.is_panicked()) {
                return Value();
            }
            acc = next;
        }
        return acc;
    }

    Value any(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || !is_callable(args[0])) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.any() expects exactly 1 function argument.");
            return Value();
        }
        const Value fn = args[0];

        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        const size_t count = vec.size();
        for (size_t i = 0; i < count && i < vec.size(); ++i) {
            Value r = vm.call_func1(fn, vec[i]);
            if (vm.is_panicked()) {
                return Value();
            }
            if (vm.is_truthy(r)) {
                return Value(true);
            }
        }
        return Value(false);
    }

    Value all(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || !is_callable(args[0])) {
            vm.runtime_error(RuntimeError::ArgumentError, "array.all() expects exactly 1 function argument.");
            return Value();
        }
        const Value fn = args[0];

        auto& vec = vm.get_heap_object<ArrayType>(obj_idx);
        const size_t count = vec.size();
        for (size_t i = 0; i < count && i < vec.size(); ++i) {
            Value r = vm.call_func1(fn, vec[i]);
            if (vm.is_panicked()) {
                return Value();
            }
            if (!vm.is_truthy(r)) {
                return Value(false);
            }
        }
        return Value(true);
    }

    static NativeMethodMap methods = {
        {"append", append},
        {"size", size},
        {"pop", pop},
        {"reverse", reverse},
        {"slice", slice},
        {"clear", clear},
        {"reserve", reserve},
        {"resize", resize},
        {"map", map},
        {"filter", filter},
        {"find", find},
        {"index_of", index_of},
        {"last_index_of", last_index_of},
        {"contains", contains},
        {"insert", insert},
        {"remove", remove},
        {"extend", extend},
        {"sort", sort},
        {"reduce", reduce},
        {"any", any},
        {"all", all},
        {"copy", copy},
        {"to_tuple", to_tuple},
        {"count", count},
        {"unique", unique},
        {"flatten", flatten},
        {"first", first},
        {"last", last},
        {"swap", swap},
        {"sum", sum},
        {"min", min},
        {"max", max}
    };

    Value dispatch(VM& vm, HeapIdx obj_idx, const std::string& name, ArgView args) {
        auto it = methods.find(name);
        if (it == methods.end()) {
            vm.runtime_error(RuntimeError::Name, fmt::format("array has no method '{}'", name));
            return Value();
        }

        return it->second(vm, obj_idx, args);
    }
}
