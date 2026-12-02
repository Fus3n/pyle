#pragma once

#include "pyle/value.hpp"
#include "pyle/vm.hpp"
#include <iostream>
#include <ostream>

namespace pyle {

    inline void console_write(VM& vm, ArgView args, std::ostream& out, bool flush) {
        for (const auto& arg : args) {
            out << vm.value_to_string(arg);
        }
        if (flush) out.flush();
    }
}
