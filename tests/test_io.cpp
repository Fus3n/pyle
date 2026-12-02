#include "test.hpp"

TEST(io_write_and_flush) {
    Ctx t;
    CHECK_RUN(t, R"(
        let io = import("io")
        io.write("a", "b", "c")
        io.flush()
        let r = io.write("d")
        let f = io.flush()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "r", "none");
}

TEST(io_eprint) {
    Ctx t;
    StderrCap cap;
    cap.start();
    CHECK_RUN(t, R"(
        let io = import("io")
        io.eprint("e1", "e2")
        io.eprint("\n")
    )");
    std::string err = cap.stop();
    CHECK_CALM(t);
    CHECK(err.find("e1e2") != std::string::npos);
}

TEST(io_reads_at_eof) {
    Ctx t;
    CHECK_RUN(t, R"(
        let io = import("io")
        let l = io.read_line()
        let a = io.read_all()
        let b = io.read_bytes()
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "l", "none");
    CHECK_STR(t, "a", "");
    CHECK_STR(t, "b", "<bytes 0>");
}

TEST(io_read_line_eof_no_panic) {
    Ctx t;
    CHECK_RUN(t, R"(
        let io = import("io")
        let l = io.read_line()
        let alive = l == none
    )");
    CHECK_CALM(t);
    CHECK_STR(t, "alive", "true");
}
