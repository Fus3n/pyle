#pragma once

#include "pyle/value.hpp"
#include "pyle/vm.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace pyle {

    inline bool take_bytes(VM& vm, const Value& v, std::vector<uint8_t>& out) {
        if (v.tag == Value::Tag::StringRef && vm.heap_valid(v.as_ref)) {
            const std::string& s = std::get<std::string>(vm.get_heap_object(v.as_ref).data);
            out.assign(s.begin(), s.end());
            return true;
        }
        if (v.tag == Value::Tag::BytesRef && vm.heap_valid(v.as_ref)) {
            out = std::get<BytesType>(vm.get_heap_object(v.as_ref).data);
            return true;
        }
        return false;
    }

    inline Value bytes_result(VM& vm, BytesType&& bytes) {
        HeapIdx idx = vm.alloc(Object(std::move(bytes)));
        return Value(Value::Tag::BytesRef, idx);
    }
}
