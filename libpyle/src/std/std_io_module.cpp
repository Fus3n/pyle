#include "pyle/std/std_core_modules.hpp"
#include "pyle/std/std_console.hpp"
#include "pyle/std/std_io.hpp"
#include "pyle/std/std_bytes_util.hpp"
#include "pyle/binder.hpp"
#include "pyle/value.hpp"
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace pyle {

    namespace {

        Value io_write(VM& vm, ArgView args) {
            console_write(vm, args, std::cout, false);
            return Value();
        }

        Value io_flush(VM& vm, ArgView args) {
            (void)vm;
            if (args.size() != 0) {
                vm.runtime_error(RuntimeError::ArgumentError, "io.flush expects 0 arguments.");
                return Value();
            }
            std::cout.flush();
            std::fflush(nullptr);
            return Value();
        }

        Value io_eprint(VM& vm, ArgView args) {
            console_write(vm, args, std::cerr, true);
            return Value();
        }

        Value io_read_line(VM& vm, ArgView args) {
            if (args.size() != 0) {
                vm.runtime_error(RuntimeError::ArgumentError, "io.read_line expects 0 arguments.");
                return Value();
            }
            std::string line;
            if (!std::getline(std::cin, line)) {
                return Value();
            }
            return Value(Value::Tag::StringRef, vm.intern_string(line));
        }

        Value io_read_all(VM& vm, ArgView args) {
            if (args.size() != 0) {
                vm.runtime_error(RuntimeError::ArgumentError, "io.read_all expects 0 arguments.");
                return Value();
            }
            return Value(Value::Tag::StringRef, vm.intern_string(read_stream_all(std::cin)));
        }

        Value io_read_bytes(VM& vm, ArgView args) {
            if (args.size() > 1 || (args.size() == 1 && args[0].tag != Value::Tag::Int)) {
                vm.runtime_error(RuntimeError::ArgumentError, "io.read_bytes expects an optional integer count.");
                return Value();
            }
            BytesType out;
            if (args.size() == 1 && args[0].as_int >= 0) {
                out.resize(static_cast<size_t>(args[0].as_int));
                std::cin.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
                out.resize(static_cast<size_t>(std::cin.gcount()));
            } else {
                char buf[65536];
                while (std::cin) {
                    std::cin.read(buf, sizeof(buf));
                    out.insert(out.end(), buf, buf + std::cin.gcount());
                }
            }
            return bytes_result(vm, std::move(out));
        }
    }

    Value io_module_factory(VM& vm) {
        NativeModule m(vm, "io");
        m.raw_function("write", io_write)
         .raw_function("flush", io_flush)
         .raw_function("eprint", io_eprint)
         .raw_function("read_line", io_read_line)
         .raw_function("read_all", io_read_all)
         .raw_function("read_bytes", io_read_bytes);
        return m.build();
    }
}
