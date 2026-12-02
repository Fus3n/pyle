#include "test.hpp"

TEST(encoding_base64_roundtrip) {
    Ctx t;
    CHECK_RUN(t, R"(
        let enc = import("encoding")
        let e1 = enc.base64_encode("hello")
        let e2 = enc.base64_encode("foobar")
        let e3 = enc.base64_encode("")
        let d1 = enc.base64_decode("aGVsbG8=").to_string()
        let d2 = enc.base64_decode("Zm9vYmFy").to_string()
        let d3 = enc.base64_decode("").to_string()
        let rt = enc.base64_decode(enc.base64_encode("the quick brown fox")).to_string()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "e1", "aGVsbG8=");
    CHECK_STR(t, "e2", "Zm9vYmFy");
    CHECK_STR(t, "e3", "");
    CHECK_STR(t, "d1", "hello");
    CHECK_STR(t, "d2", "foobar");
    CHECK_STR(t, "d3", "");
    CHECK_STR(t, "rt", "the quick brown fox");
}

TEST(encoding_base64_binary_roundtrip) {
    Ctx t;
    CHECK_RUN(t, R"(
        let enc = import("encoding")
        let raw = Bytes([0, 1, 2, 253, 254, 255])
        let decoded = enc.base64_decode(enc.base64_encode(raw))
        let back = enc.hex_encode(decoded)
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "back", "000102fdfeff");
}

TEST(encoding_base64url) {
    Ctx t;
    CHECK_RUN(t, R"(
        let enc = import("encoding")
        let e = enc.base64url_encode("hello")
        let d = enc.base64url_decode("aGVsbG8").to_string()
        let bin = Bytes([251, 255, 191])
        let rt = enc.hex_encode(enc.base64url_decode(enc.base64url_encode(bin)))
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "e", "aGVsbG8");
    CHECK_STR(t, "d", "hello");
    CHECK_STR(t, "rt", "fbffbf");
}

TEST(encoding_hex_roundtrip) {
    Ctx t;
    CHECK_RUN(t, R"(
        let enc = import("encoding")
        let e1 = enc.hex_encode("hello")
        let e2 = enc.hex_encode(Bytes([0, 255, 16]))
        let d1 = enc.hex_decode("68656C6C6F").to_string()
        let d2 = enc.hex_encode(enc.hex_decode("00ff10"))
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "e1", "68656c6c6f");
    CHECK_STR(t, "e2", "00ff10");
    CHECK_STR(t, "d1", "hello");
    CHECK_STR(t, "d2", "00ff10");
}

TEST(encoding_errors) {
    Ctx t;
    CHECK_RUN(t, R"(
        let enc = import("encoding")
        let x = enc.hex_decode("abc")
    )");
    CHECK(t.panicked());
}

TEST(encoding_url) {
    Ctx t;
    CHECK_RUN(t, R"(
        let enc = import("encoding")
        let e1 = enc.url_encode("a b&c=d")
        let d1 = enc.url_decode("a%20b%26c%3Dd")
        let d2 = enc.url_decode("a+b")
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "e1", "a%20b%26c%3Dd");
    CHECK_STR(t, "d1", "a b&c=d");
    CHECK_STR(t, "d2", "a b");
}
