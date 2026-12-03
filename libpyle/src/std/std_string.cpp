#include "pyle/std/std_string.hpp"
#include "pyle/value.hpp"
#include "pyle/vm.hpp"
#include <sstream>

namespace  pyle::StringMethods {
    Value size(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.size() takes 0 arguments.");
            return Value();
        }

        auto& str = vm.get_heap_object<std::string>(obj_idx);
        return Value(static_cast<int64_t>(str.size()));
    }

    pyle::Value to_num(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(pyle::RuntimeError::ArgumentError, "string.to_num() takes 0 arguments.");
            return pyle::Value();
        }

        auto& str = vm.get_heap_object<std::string>(obj_idx);

        size_t a = str.find_first_not_of(" \t\n\r");
        if (a == std::string::npos) return pyle::Value();
        std::string t = str.substr(a, str.find_last_not_of(" \t\n\r") - a + 1);
        try {
            size_t pos = 0;
            int64_t i = std::stoll(t, &pos);
            if (pos == t.size()) return pyle::Value(i);
        } catch (...) {
        }
        try {
            size_t pos = 0;
            double d = std::stod(t, &pos);
            if (pos == t.size()) return pyle::Value(d);
        } catch (...) {
        }
        return pyle::Value();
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
            vm.runtime_error(RuntimeError::ArgumentError, "string.slice() expects either 2 integers (start, end) or 1 range.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);

        if (start < 0) start = 0;
        if (end > static_cast<int64_t>(str.size())) end = str.size();

        if (start >= end) {
            return Value(Value::Tag::StringRef, vm.intern_string(""));
        }

        std::string sub = str.substr(start, end - start);
        return Value(Value::Tag::StringRef, vm.intern_string(sub));
    }

    Value is_digit(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.is_digit() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        if (str.empty()) return Value(false);
        
        for (char c : str) {
            if (!std::isdigit(static_cast<unsigned char>(c))) {
                return Value(false);
            }
        }
        return Value(true);
    }

    Value is_alpha(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.is_alpha() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        if (str.empty()) return Value(false);
        
        for (char c : str) {
            if (!std::isalpha(static_cast<unsigned char>(c))) {
                return Value(false);
            }
        }
        return Value(true);
    }

    Value is_alnum(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.is_alnum() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        if (str.empty()) return Value(false);
        
        for (char c : str) {
            if (!std::isalnum(static_cast<unsigned char>(c))) {
                return Value(false);
            }
        }
        return Value(true);
    }

    Value is_space(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.is_space() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        if (str.empty()) return Value(false);
        
        for (char c : str) {
            if (!std::isspace(static_cast<unsigned char>(c))) {
                return Value(false);
            }
        }
        return Value(true);
    }

    Value join(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || args[0].tag != Value::Tag::ArrayRef) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.join() expects exactly 1 array argument.");
            return Value();
        }

        const auto& delim = vm.get_heap_object<std::string>(obj_idx);
        const auto& arr = vm.get_heap_object<ArrayType>(args[0].as_ref);

        if (arr.empty()) {
            return Value(Value::Tag::StringRef, vm.intern_string(""));
        }

        std::stringstream ss;
        for (size_t i = 0; i < arr.size(); ++i) {
            ss << vm.value_to_string(arr[i]);
            if (i < arr.size() - 1) {
                ss << delim;
            }
        }
        HeapIdx idx = vm.intern_string(ss.str());
        return Value(Value::Tag::StringRef, idx);
    }

    Value split(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() > 1 || (args.size() == 1 && args[0].tag != Value::Tag::StringRef)) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.split() expects an optional string delimiter.");
            return Value();
        }

        const std::string& str = vm.get_heap_object<std::string>(obj_idx);
        const bool whitespace_mode = args.size() == 0;

        bool was_enabled = vm.is_gc_enabled();
        vm.set_gc_enabled(false);

        ArrayType parts;
        if (whitespace_mode) {
            size_t i = 0;
            const size_t n = str.size();
            while (i < n) {
                while (i < n && std::isspace(static_cast<unsigned char>(str[i]))) ++i;
                if (i >= n) break;
                const size_t start = i;
                while (i < n && !std::isspace(static_cast<unsigned char>(str[i]))) ++i;
                parts.push_back(Value(Value::Tag::StringRef, vm.intern_string(str.substr(start, i - start))));
            }
        } else {
            const std::string& delim = vm.get_heap_object<std::string>(args[0].as_ref);
            if (delim.empty()) {
                for (char c : str)
                    parts.push_back(Value(Value::Tag::StringRef, vm.intern_string(std::string(1, c))));
            } else {
                size_t start = 0, end = str.find(delim);
                while (end != std::string::npos) {
                    parts.push_back(Value(Value::Tag::StringRef, vm.intern_string(str.substr(start, end - start))));
                    start = end + delim.size();
                    end = str.find(delim, start);
                }
                parts.push_back(Value(Value::Tag::StringRef, vm.intern_string(str.substr(start))));
            }
        }

        vm.set_gc_enabled(was_enabled);
        HeapIdx arr_idx = vm.alloc(Object(std::move(parts)));
        return Value(Value::Tag::ArrayRef, arr_idx);
    }

    Value count(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || args[0].tag != Value::Tag::StringRef) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.count() expects exactly 1 string argument.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        const auto& sub = vm.get_heap_object<std::string>(args[0].as_ref);
        if (sub.empty()) {
            return Value(static_cast<int64_t>(str.size()) + 1);
        }
        int64_t hits = 0;
        size_t pos = 0;
        size_t found = str.find(sub, pos);
        while (found != std::string::npos) {
            ++hits;
            pos = found + sub.size();
            found = str.find(sub, pos);
        }
        return Value(hits);
    }

    Value reverse(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.reverse() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        std::string out(str.rbegin(), str.rend());
        return Value(Value::Tag::StringRef, vm.intern_string(out));
    }

    Value is_upper(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.is_upper() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        if (str.empty()) return Value(false);
        for (char c : str) {
            if (std::isalpha(static_cast<unsigned char>(c)) && !std::isupper(static_cast<unsigned char>(c))) {
                return Value(false);
            }
        }
        return Value(true);
    }

    Value is_lower(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.is_lower() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        if (str.empty()) return Value(false);
        for (char c : str) {
            if (std::isalpha(static_cast<unsigned char>(c)) && !std::islower(static_cast<unsigned char>(c))) {
                return Value(false);
            }
        }
        return Value(true);
    }

    Value lower(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.lower() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        std::string result = str;
        for (char& c : result) {
            c = std::tolower(static_cast<unsigned char>(c));
        }
        return Value(Value::Tag::StringRef, vm.intern_string(result));
    }

    Value upper(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.upper() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        std::string result = str;
        for (char& c : result) {
            c = std::toupper(static_cast<unsigned char>(c));
        }
        return Value(Value::Tag::StringRef, vm.intern_string(result));
    }

    Value to_bytes(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.to_bytes() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        BytesType bytes(str.begin(), str.end());

        HeapIdx idx = vm.alloc(Object(std::move(bytes)));
        return Value(Value::Tag::BytesRef, idx);
    }

    Value trim(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.trim() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        const size_t first = str.find_first_not_of(" \t\n\r\f\v");
        if (first == std::string::npos) {
            return Value(Value::Tag::StringRef, vm.intern_string(""));
        }
        const size_t last = str.find_last_not_of(" \t\n\r\f\v");
        return Value(Value::Tag::StringRef, vm.intern_string(str.substr(first, last - first + 1)));
    }

    Value contains(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || args[0].tag != Value::Tag::StringRef) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.contains() expects exactly 1 string argument.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        const auto& sub = vm.get_heap_object<std::string>(args[0].as_ref);
        return Value(str.find(sub) != std::string::npos);
    }

    Value index_of(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() < 1 || args.size() > 2 ||
            args[0].tag != Value::Tag::StringRef ||
            (args.size() == 2 && args[1].tag != Value::Tag::Int)) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.index_of() expects (sub: string, start: int?).");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        const auto& sub = vm.get_heap_object<std::string>(args[0].as_ref);
        size_t start = 0;
        if (args.size() == 2) {
            int64_t s = args[1].as_int;
            if (s < 0) s = 0;
            if (s > static_cast<int64_t>(str.size())) return Value();
            start = static_cast<size_t>(s);
        }
        const size_t pos = str.find(sub, start);
        if (pos == std::string::npos) return Value();
        return Value(static_cast<int64_t>(pos));
    }

    Value last_index_of(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || args[0].tag != Value::Tag::StringRef) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.last_index_of() expects exactly 1 string argument.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        const auto& sub = vm.get_heap_object<std::string>(args[0].as_ref);
        const size_t pos = str.rfind(sub);
        if (pos == std::string::npos) return Value();
        return Value(static_cast<int64_t>(pos));
    }

    Value repeat(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || args[0].tag != Value::Tag::Int) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.repeat() expects 1 integer argument.");
            return Value();
        }
        const int64_t n = args[0].as_int;
        if (n < 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.repeat() count cannot be negative.");
            return Value();
        }
        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        std::string out;
        out.reserve(str.size() * static_cast<size_t>(n));
        for (int64_t i = 0; i < n; ++i) {
            out += str;
        }
        return Value(Value::Tag::StringRef, vm.intern_string(out));
    }

    Value ltrim(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.ltrim() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        const size_t first = str.find_first_not_of(" \t\n\r\f\v");
        if (first == std::string::npos) {
            return Value(Value::Tag::StringRef, vm.intern_string(""));
        }
        return Value(Value::Tag::StringRef, vm.intern_string(str.substr(first)));
    }

    Value rtrim(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.rtrim() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        const size_t last = str.find_last_not_of(" \t\n\r\f\v");
        if (last == std::string::npos) {
            return Value(Value::Tag::StringRef, vm.intern_string(""));
        }
        return Value(Value::Tag::StringRef, vm.intern_string(str.substr(0, last + 1)));
    }

    Value ord(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 0) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.ord() expects 0 arguments.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        if (str.empty()) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.ord() called on an empty string.");
            return Value();
        }
        return Value(static_cast<int64_t>(static_cast<unsigned char>(str[0])));
    }

    Value starts_with(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || args[0].tag != Value::Tag::StringRef) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.starts_with() expects exactly 1 string argument.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        const auto& prefix = vm.get_heap_object<std::string>(args[0].as_ref);
        if (prefix.size() > str.size()) {
            return Value(false);
        }
        return Value(str.compare(0, prefix.size(), prefix) == 0);
    }

    Value ends_with(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 1 || args[0].tag != Value::Tag::StringRef) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.ends_with() expects exactly 1 string argument.");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        const auto& suffix = vm.get_heap_object<std::string>(args[0].as_ref);
        if (suffix.size() > str.size()) {
            return Value(false);
        }
        return Value(str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0);
    }

    Value replace(VM& vm, HeapIdx obj_idx, ArgView args) {
        if (args.size() != 2 || args[0].tag != Value::Tag::StringRef || args[1].tag != Value::Tag::StringRef) {
            vm.runtime_error(RuntimeError::ArgumentError, "string.replace() expects (old: string, new: string).");
            return Value();
        }

        const auto& str = vm.get_heap_object<std::string>(obj_idx);
        const auto& old = vm.get_heap_object<std::string>(args[0].as_ref);
        const auto& replacement = vm.get_heap_object<std::string>(args[1].as_ref);
        if (old.empty()) {
            return Value(Value::Tag::StringRef, vm.intern_string(str));
        }

        std::string out;
        out.reserve(str.size());
        size_t pos = 0;
        size_t found = str.find(old, pos);
        while (found != std::string::npos) {
            out.append(str, pos, found - pos);
            out += replacement;
            pos = found + old.size();
            found = str.find(old, pos);
        }
        out.append(str, pos, std::string::npos);
        return Value(Value::Tag::StringRef, vm.intern_string(out));
    }

    static NativeMethodMap methods = {
        {"size", size},
        {"to_num", to_num},
        {"slice", slice},
        {"is_digit", is_digit},
        {"is_alpha", is_alpha},
        {"is_alnum", is_alnum},
        {"is_space", is_space},
        {"join", join},
        {"lower", lower},
        {"upper", upper},
        {"split", split},
        {"count", count},
        {"reverse", reverse},
        {"is_upper", is_upper},
        {"is_lower", is_lower},
        {"to_bytes", to_bytes},
        {"trim", trim},
        {"ltrim", ltrim},
        {"rtrim", rtrim},
        {"contains", contains},
        {"index_of", index_of},
        {"last_index_of", last_index_of},
        {"repeat", repeat},
        {"ord", ord},
        {"starts_with", starts_with},
        {"ends_with", ends_with},
        {"replace", replace},
    };

    Value dispatch(VM& vm, HeapIdx obj_idx, const std::string& name, ArgView args) {
        const auto it = methods.find(name);
        if (it == methods.end()) {
            vm.runtime_error(RuntimeError::Name, "string has no method '" + name + "'.");
            return Value();
        }

        return it->second(vm, obj_idx, args);
    }
}
