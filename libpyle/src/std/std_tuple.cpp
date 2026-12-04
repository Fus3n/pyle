#include "pyle/std/std_tuple.hpp"
#include "pyle/value.hpp"
#include "pyle/vm.hpp"
#include <fmt/format.h>

namespace pyle::TupleMethods {

    Value size(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "tuple.size() takes 0 arguments.");
            return Value();
        }
        const auto& t = vm.get_heap_object<Tuple>(obj_idx);
        return Value(static_cast<int64_t>(t.count));
    }

    Value to_array(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "tuple.to_array() takes 0 arguments.");
            return Value();
        }
        const auto& t = vm.get_heap_object<Tuple>(obj_idx);
        ArrayType out(t.items.get(), t.items.get() + t.count);
        HeapIdx idx = vm.alloc(Object(std::move(out)));
        return Value(Value::Tag::ArrayRef, idx);
    }

    static NativeMethodMap methods = {
        {"size", size},
        {"to_array", to_array}
    };

    Value dispatch(VM& vm, HeapIdx obj_idx, const std::string& name, ArgView args) {
        auto it = methods.find(name);
        if (it == methods.end()) {
            vm.runtime_error(RuntimeError::Name, fmt::format("tuple has no method '{}'.", name));
            return Value();
        }
        return it->second(vm, obj_idx, args);
    }
}
