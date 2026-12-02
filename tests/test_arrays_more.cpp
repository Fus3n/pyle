#include "test.hpp"

TEST(array_append_variadic) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = []
        a.append(1, 2, 3)
        let b = [9]
        b.append(10, 11)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "a", "[1, 2, 3]");
    CHECK_STR(t, "b", "[9, 10, 11]");
}

TEST(array_append_no_args) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = []
        a.append()
    )");
    CHECK(t.panicked());
}

TEST(array_pop_count) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2, 3, 4, 5]
        let tail = a.pop(2)
        let rest = a.slice(0, a.size())
        let single = a.pop()
        let over = [1, 2].pop(10)
        let zero = [1, 2].pop(0)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "tail", "[4, 5]");
    CHECK_STR(t, "rest", "[1, 2, 3]");
    CHECK_STR(t, "single", "3");
    CHECK_STR(t, "over", "[1, 2]");
    CHECK_STR(t, "zero", "[]");
}

TEST(array_index_of_start) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2, 1, 2, 1]
        let first = a.index_of(1)
        let second = a.index_of(1, 1)
        let missing = a.index_of(1, 5)
        let last = a.last_index_of(1)
        let last2 = a.last_index_of(2)
        let lastmiss = a.last_index_of(99)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "first", "0");
    CHECK_STR(t, "second", "2");
    CHECK_STR(t, "missing", "none");
    CHECK_STR(t, "last", "4");
    CHECK_STR(t, "last2", "3");
    CHECK_STR(t, "lastmiss", "none");
}

TEST(array_copy_is_independent) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2, 3]
        let b = a.copy()
        b.append(4)
        let a_size = a.size()
        let b_size = b.size()
        let inner = [1]
        let shallow = [inner].copy()
        inner.append(2)
        let shared = shallow[0].size()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "a_size", "3");
    CHECK_STR(t, "b_size", "4");
    CHECK_STR(t, "shared", "2");
}

TEST(array_count) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2, 3, 4, 5, 6]
        let evens = a.count(fn(x) => x % 2 == 0)
        let hits = a.count(fn(x) => x > 99)
        let empty = [].count(fn(x) => true)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "evens", "3");
    CHECK_STR(t, "hits", "0");
    CHECK_STR(t, "empty", "0");
}

TEST(array_unique) {
    Ctx t;
    CHECK_RUN(t, R"(
        let nums = [1, 2, 1, 3, 2, 1]
        let u = nums.unique()
        let strs = ["a", "b", "a", "c"]
        let us = strs.unique()
        let orig = nums.size()
        let unreachable = nums.unique()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "u", "[1, 2, 3]");
    CHECK_STR(t, "us", "[a, b, c]");
    CHECK_STR(t, "orig", "6");
}

TEST(array_unique_identity) {
    Ctx t;
    CHECK_RUN(t, R"(
        let inner = [1]
        let a = [inner, [1], inner]
        let u = a.unique()
        let n = u.size()
        let zero_ident = a.index_of(inner) == a.last_index_of(inner)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "n", "2");
    CHECK_STR(t, "zero_ident", "false");
}

TEST(array_flatten) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, [2, 3], [4, [5, 6]]]
        let one = a.flatten()
        let zero = a.flatten(0)
        let onelevel = a.flatten(1)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "one", "[1, 2, 3, 4, 5, 6]");
    CHECK_STR(t, "zero", "[1, [2, 3], [4, [5, 6]]]");
    CHECK_STR(t, "onelevel", "[1, 2, 3, 4, [5, 6]]");
}

TEST(array_first_last) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [10, 20, 30]
        let f = a.first()
        let l = a.last()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "f", "10");
    CHECK_STR(t, "l", "30");
}

TEST(array_first_last_empty) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = []
        let f = a.first()
    )");
    CHECK(t.panicked());
}

TEST(array_swap) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2, 3]
        a.swap(0, 2)
        let s = a.slice(0, a.size())
        a.swap(1, 1)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "s", "[3, 2, 1]");
}

TEST(array_swap_bounds) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2]
        a.swap(0, 5)
    )");
    CHECK(t.panicked());
}

TEST(array_sum) {
    Ctx t;
    CHECK_RUN(t, R"(
        let ints = [1, 2, 3, 4]
        let si = ints.sum()
        let floats = [1.5, 2.5]
        let sf = floats.sum()
        let mixed = [1, 2.5]
        let sm = mixed.sum()
        let empty = [].sum()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "si", "10");
    CHECK_STR(t, "sf", "4");
    CHECK_STR(t, "sm", "3.5");
    CHECK_STR(t, "empty", "0");
}

TEST(array_sum_bad_type) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, "two"]
        let s = a.sum()
    )");
    CHECK(t.panicked());
}

TEST(array_min_max) {
    Ctx t;
    CHECK_RUN(t, R"(
        let ints = [3, 1, 4, 1, 5]
        let mn = ints.min()
        let mx = ints.max()
        let floats = [2.5, 0.5, 3.5]
        let fmn = floats.min()
        let fmx = floats.max()
        let mixed = [2, 1.5, 3]
        let mmn = mixed.min()
        let mmx = mixed.max()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "mn", "1");
    CHECK_STR(t, "mx", "5");
    CHECK_STR(t, "fmn", "0.5");
    CHECK_STR(t, "fmx", "3.5");
    CHECK_STR(t, "mmn", "1.5");
    CHECK_STR(t, "mmx", "3");
}

TEST(array_min_empty) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = []
        let m = a.min()
    )");
    CHECK(t.panicked());
}

TEST(array_count_gc_pressure) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = []
        for i in 0..300 { a.append([i, i % 2]) }
        let evens = a.count(fn(x) {
            let churn = []
            for k in 0..10 { churn.append([k]) }
            return x[1] == 0
        })
        let n = a.size()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "evens", "150");
    CHECK_STR(t, "n", "300");
}