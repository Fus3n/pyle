#pragma once

#include <array>
#include <cstdint>
#include <cstddef>

namespace pyle {

    class Random {
    public:
        Random() noexcept;

        void seed(uint64_t seed) noexcept;
        void seed_entropy() noexcept;

        uint64_t next() noexcept;
        double next_double() noexcept;
        uint64_t next_bounded(uint64_t bound) noexcept;

    private:
        std::array<uint64_t, 4> state{};

        static uint64_t rotl(uint64_t x, int k) noexcept;
        static uint64_t splitmix64(uint64_t& x) noexcept;
    };
}
