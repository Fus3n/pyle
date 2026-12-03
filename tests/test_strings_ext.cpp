#include "test.hpp"

TEST(string_index_of) {
    Ctx t;
    CHECK_RUN(t, R"(
        let s = "banana"
        let f = s.index_of("an")
        let second = s.index_of("an", 2)
        let missing = s.index_of("zz")
        let last = s.last_index_of("an")
        let lastmiss = s.last_index_of("zz")
        let from_end = s.index_of("a", 5)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "f", "1");
    CHECK_STR(t, "second", "3");
    CHECK_STR(t, "missing", "none");
    CHECK_STR(t, "last", "3");
    CHECK_STR(t, "lastmiss", "none");
    CHECK_STR(t, "from_end", "5");
}

TEST(string_index_of_empty_sub) {
    Ctx t;
    CHECK_RUN(t, R"(
        let s = "abc"
        let f = s.index_of("")
        let l = s.last_index_of("")
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "f", "0");
    CHECK_STR(t, "l", "3");
}

TEST(string_repeat) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = "ab".repeat(3)
        let zero = "x".repeat(0)
        let one = "hi".repeat(1)
        let big = "=".repeat(10)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "a", "ababab");
    CHECK_STR(t, "zero", "");
    CHECK_STR(t, "one", "hi");
    CHECK_STR(t, "big", "==========");
}

TEST(string_repeat_negative) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = "x".repeat(-1)
    )");
    CHECK(t.panicked());
}

TEST(string_count) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = "banana".count("an")
        let b = "banana".count("a")
        let c = "aaaa".count("aa")
        let d = "abc".count("z")
        let e = "abc".count("")
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "a", "2");
    CHECK_STR(t, "b", "3");
    CHECK_STR(t, "c", "2");
    CHECK_STR(t, "d", "0");
    CHECK_STR(t, "e", "4");
}

TEST(string_reverse) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = "hello".reverse()
        let b = "".reverse()
        let c = "a".reverse()
        let rt = "abc".reverse()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "a", "olleh");
    CHECK_STR(t, "b", "");
    CHECK_STR(t, "c", "a");
    CHECK_STR(t, "rt", "cba");
}

TEST(string_is_upper_lower) {
    Ctx t;
    CHECK_RUN(t, R"(
        let u1 = "HELLO".is_upper()
        let u2 = "Hello".is_upper()
        let u3 = "ABC123".is_upper()
        let u4 = "".is_upper()
        let l1 = "hello".is_lower()
        let l2 = "hellO".is_lower()
        let l3 = "abc123".is_lower()
        let l4 = "".is_lower()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "u1", "true");
    CHECK_STR(t, "u2", "false");
    CHECK_STR(t, "u3", "true");
    CHECK_STR(t, "u4", "false");
    CHECK_STR(t, "l1", "true");
    CHECK_STR(t, "l2", "false");
    CHECK_STR(t, "l3", "true");
    CHECK_STR(t, "l4", "false");
}

TEST(string_split_whitespace) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = "  hello   world  ".split()
        let b = "a b c".split()
        let c = "   ".split()
        let d = "".split()
        let e = "one".split()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "a", "[hello, world]");
    CHECK_STR(t, "b", "[a, b, c]");
    CHECK_STR(t, "c", "[]");
    CHECK_STR(t, "d", "[]");
    CHECK_STR(t, "e", "[one]");
}

TEST(string_split_delim_still_works) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = "a,b,c".split(",")
        let b = "abc".split("")
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "a", "[a, b, c]");
    CHECK_STR(t, "b", "[a, b, c]");
}

TEST(string_ltrim_rtrim) {
    Ctx t;
    CHECK_RUN(t, R"(
        let s = "  hello  "
        let l = s.ltrim()
        let r = s.rtrim()
        let both = s.trim()
        let all_ws = "   ".ltrim()
        let no_ws = "abc".rtrim()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "l", "hello  ");
    CHECK_STR(t, "r", "  hello");
    CHECK_STR(t, "both", "hello");
    CHECK_STR(t, "all_ws", "");
    CHECK_STR(t, "no_ws", "abc");
}

TEST(string_ord_chr) {
    Ctx t;
    CHECK_RUN(t, R"(
        let a = "A".ord()
        let zero = "0".ord()
        let space = " ".ord()
        let c1 = chr(65)
        let c2 = chr(97)
        let c3 = chr(48)
        let rt = chr("P".ord())
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "a", "65");
    CHECK_STR(t, "zero", "48");
    CHECK_STR(t, "space", "32");
    CHECK_STR(t, "c1", "A");
    CHECK_STR(t, "c2", "a");
    CHECK_STR(t, "c3", "0");
    CHECK_STR(t, "rt", "P");
}

TEST(string_ord_empty) {
    Ctx t;
    CHECK_RUN(t, R"(
        let x = "".ord()
    )");
    CHECK(t.panicked());
}

TEST(string_chr_range) {
    Ctx t;
    CHECK_RUN(t, R"(
        let x = chr(300)
    )");
    CHECK(t.panicked());
}

TEST(string_ord_chr_build) {
    Ctx t;
    CHECK_RUN(t, R"(
        let letters = []
        for i in 0..26 {
            letters.append(chr(65 + i))
        }
        let s = "".join(letters)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "s", "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
}

TEST(string_methods_return_strings) {
    Ctx t;
    CHECK_RUN(t, R"(
        let s = "hello"
        let upper = s.upper()
        let sliced = s.slice(1, 3)
        let repeated = "ab".repeat(2)
        let t1 = upper + sliced + repeated
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "t1", "HELLOelabab");
}

TEST(string_concat_via_repeat_bits) {
    Ctx t;
    CHECK_RUN(t, R"(
        fn padded(n, width) {
            let s = tostring(n)
            while s.size() < width {
                s = "0" + s
            }
            return s
        }
        let p = padded(42, 5)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "p", "00042");
}
