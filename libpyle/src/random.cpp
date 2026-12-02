#include "pyle/random.hpp"

#include <chrono>

namespace pyle {

    Random::Random() noexcept {
        seed_entropy();
    }

    void Random::seed(uint64_t s) noexcept {
        uint64_t x = s;
        for (size_t i = 0; i < state.size(); ++i) state[i] = splitmix64(x);
        if ((state[0] | state[1] | state[2] | state[3]) == 0) state[0] = 0x9E3779B97F4A7C15ULL;
    }

    void Random::seed_entropy() noexcept {
        const auto now = static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
        const uint64_t addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(this));
        static uint64_t counter = 0;
        seed(now ^ (addr << 17) ^ (counter++ * 0x9E3779B97F4A7C15ULL));
    }

    uint64_t Random::next() noexcept {
        const uint64_t s0 = state[0];
        const uint64_t s1 = state[1];
        const uint64_t s2 = state[2] ^ s0;
        const uint64_t s3 = state[3] ^ s1;
        const uint64_t result = rotl(s1 * 5, 7) * 9;
        state[0] = s0 ^ s3;
        state[1] = s1 ^ s2;
        state[2] = s2 ^ (s1 << 17);
        state[3] = rotl(s3, 45);
        return result;
    }

    double Random::next_double() noexcept {
        return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
    }

    uint64_t Random::next_bounded(uint64_t bound) noexcept {
        const uint64_t threshold = (0ULL - bound) % bound;
        for (;;) {
            const uint64_t r = next();
            if (r >= threshold) return r % bound;
        }
    }

    uint64_t Random::rotl(uint64_t x, int k) noexcept {
        return (x << k) | (x >> (64 - k));
    }

    uint64_t Random::splitmix64(uint64_t& x) noexcept {
        uint64_t z = (x += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }
}
