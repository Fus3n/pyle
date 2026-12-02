#include "test.hpp"

TEST(math_random_range) {
    Ctx t;
    CHECK_RUN(t, R"(
        let math = import("math")
        let ok = true
        let i = 0
        while i < 1000 {
            let r = math.random()
            if r < 0.0 or r >= 1.0 { ok = false }
            i += 1
        }
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "ok", "true");
}

TEST(math_randint_bounds) {
    Ctx t;
    CHECK_RUN(t, R"(
        let math = import("math")
        let ok = true
        let i = 0
        while i < 1000 {
            let r = math.randint(-3, 7)
            if r < -3 or r > 7 { ok = false }
            i += 1
        }
        let fixed = math.randint(5, 5)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "ok", "true");
    CHECK_STR(t, "fixed", "5");
}

TEST(math_randfloat_range) {
    Ctx t;
    CHECK_RUN(t, R"(
        let math = import("math")
        let ok = true
        let i = 0
        while i < 1000 {
            let r = math.randfloat(2.0, 5.0)
            if r < 2.0 or r >= 5.0 { ok = false }
            i += 1
        }
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "ok", "true");
}

TEST(math_rand_seed_determinism) {
    Ctx t;
    CHECK_RUN(t, R"(
        let math = import("math")
        math.rand_seed(12345)
        let a = []
        let i = 0
        while i < 64 { a.append(math.randint(0, 1000000)); i += 1 }
        math.rand_seed(12345)
        let b = []
        i = 0
        while i < 64 { b.append(math.randint(0, 1000000)); i += 1 }
        math.rand_seed(999)
        let c = []
        i = 0
        while i < 64 { c.append(math.randint(0, 1000000)); i += 1 }
        let same = tostring(a) == tostring(b)
        let diff = tostring(a) != tostring(c)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "same", "true");
    CHECK_STR(t, "diff", "true");
}

TEST(math_rand_choice) {
    Ctx t;
    CHECK_RUN(t, R"(
        let math = import("math")
        let arr = [10, 20, 30]
        let ok = true
        let i = 0
        while i < 200 {
            let v = math.rand_choice(arr)
            if v != 10 and v != 20 and v != 30 { ok = false }
            i += 1
        }
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "ok", "true");
}

TEST(math_rand_choice_empty) {
    Ctx t;
    CHECK_RUN(t, R"(
        let math = import("math")
        let x = math.rand_choice([])
    )");
    CHECK(t.panicked());
}

TEST(math_rand_shuffle) {
    Ctx t;
    CHECK_RUN(t, R"(
        let math = import("math")
        let a = [1, 2, 3, 4, 5]
        math.rand_shuffle(a)
        let n = a.size()
        let sum = 0
        for v in a { sum += v }
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "n", "5");
    CHECK_STR(t, "sum", "15");
}
