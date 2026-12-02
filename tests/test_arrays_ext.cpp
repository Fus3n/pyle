#include "test.hpp"

TEST(array_contains_insert_remove) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2, 3]
        let c1 = a.contains(2)
        let c2 = a.contains(99)
        let cs = ["x", "y"].contains("y")
        a.insert(1, 99)
        let after_insert = a.slice(0, a.size())
        let removed = a.remove(0)
        a.insert(a.size(), 7)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "c1", "true");
    CHECK_STR(t, "c2", "false");
    CHECK_STR(t, "cs", "true");
    CHECK_STR(t, "after_insert", "[1, 99, 2, 3]");
    CHECK_STR(t, "removed", "1");
    CHECK_STR(t, "a", "[99, 2, 3, 7]");
}

TEST(array_contains_identity) {
    Ctx t;
    CHECK_RUN(t, R"(
        let inner = [1]
        let arr = [inner, [2]]
        let by_identity = arr.contains(inner)
        let by_value = arr.contains([1])
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "by_identity", "true");
    CHECK_STR(t, "by_value", "false");
}

TEST(array_insert_bounds) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2]
        a.insert(5, 9)
    )");
    CHECK(t.panicked());
}

TEST(array_remove_bounds) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2]
        a.remove(-1)
    )");
    CHECK(t.panicked());
}

TEST(array_extend) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2]
        a.extend([3, 4])
        let b = [1]
        b.extend(b)
        let c = []
        c.extend([7, 8])
        c.extend([])
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "a", "[1, 2, 3, 4]");
    CHECK_STR(t, "b", "[1, 1]");
    CHECK_STR(t, "c", "[7, 8]");
}

TEST(array_sort_default) {
    Ctx t;
    CHECK_RUN(t, R"(
        let nums = [5, 1, 4, 2, 3]
        nums.sort()
        let f = [3.5, 1.2, 2.8]
        f.sort()
        let s = ["banana", "apple", "cherry"]
        s.sort()
        let mixed = [2, 1.5]
        mixed.sort()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "nums", "[1, 2, 3, 4, 5]");
    CHECK_STR(t, "f", "[1.2, 2.8, 3.5]");
    CHECK_STR(t, "s", "[apple, banana, cherry]");
    CHECK_STR(t, "mixed", "[1.5, 2]");
}

TEST(array_sort_comparator) {
    Ctx t;
    CHECK_RUN(t, R"(
        let desc = [1, 5, 3, 2, 4]
        desc.sort(fn(a, b) => a > b)
        let words = ["aaa", "b", "cc"]
        words.sort(fn(a, b) => a.size() < b.size())
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "desc", "[5, 4, 3, 2, 1]");
    CHECK_STR(t, "words", "[b, cc, aaa]");
}

TEST(array_sort_bad_type) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [[1], [2]]
        a.sort()
    )");
    CHECK(t.panicked());
}

TEST(array_reduce) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2, 3, 4]
        let sum = a.reduce(fn(acc, x) => acc + x, 0)
        let no_init = a.reduce(fn(acc, x) => acc + x)
        let joined = ["a", "b", "c"].reduce(fn(acc, x) => acc + x, "")
        let empty_seed = [].reduce(fn(acc, x) => acc + x, 10)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "sum", "10");
    CHECK_STR(t, "no_init", "10");
    CHECK_STR(t, "joined", "abc");
    CHECK_STR(t, "empty_seed", "10");
}

TEST(array_reduce_empty_no_init) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = []
        let r = a.reduce(fn(acc, x) => acc + x)
    )");
    CHECK(t.panicked());
}

TEST(array_any_all) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2, 3, 4]
        let any_even = a.any(fn(x) => x % 2 == 0)
        let any_big = a.any(fn(x) => x > 99)
        let all_pos = a.all(fn(x) => x > 0)
        let all_even = a.all(fn(x) => x % 2 == 0)
        let empty_any = [].any(fn(x) => true)
        let empty_all = [].all(fn(x) => false)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "any_even", "true");
    CHECK_STR(t, "any_big", "false");
    CHECK_STR(t, "all_pos", "true");
    CHECK_STR(t, "all_even", "false");
    CHECK_STR(t, "empty_any", "false");
    CHECK_STR(t, "empty_all", "true");
}

TEST(array_sort_gc_pressure) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = []
        for i in 0..200 {
            a.append([i % 7, i])
        }
        a.sort(fn(x, y) {
            let churn = []
            for k in 0..20 { churn.append([k, "pad"]) }
            return x[0] < y[0]
        })
        let n = a.size()
        let first = a[0][0]
        let last = a[199][0]
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "n", "200");
    CHECK_STR(t, "last", "6");
}

TEST(array_reduce_gc_pressure) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2, 3, 4]
        let r = a.reduce(fn(acc, x) {
            let churn = []
            for k in 0..50 { churn.append([k, "x"]) }
            return acc + x
        }, 0)
        let lists = [[1], [2], [3]]
        let combined = lists.reduce(fn(acc, x) {
            let churn = []
            for k in 0..50 { churn.append([k]) }
            acc.extend(x)
            return acc
        }, [])
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "r", "10");
    CHECK_STR(t, "combined", "[1, 2, 3]");
}

TEST(array_mutator_callbacks_error) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = [1, 2, 3]
        let r = a.any(fn(x) { if x == 2 { return [1][5] } return false })
    )");
    CHECK(t.panicked());
}
