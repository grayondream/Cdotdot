// format() returns the library string (explicit destroy).

#include <gtest/gtest.h>

#include "TestHarness.h"

#include <spdlog/spdlog.h>

namespace {

class FormatLibraryTest : public ::testing::Test {
protected:
    void SetUp() override {
        spdlog::set_level(spdlog::level::off);
        static bool init = false;
        if (!init) {
            llvm::InitializeAllTargetInfos();
            llvm::InitializeAllTargets();
            llvm::InitializeAllTargetMCs();
            llvm::InitializeAllAsmParsers();
            llvm::InitializeAllAsmPrinters();
            init = true;
        }
    }
};

} // namespace

TEST_F(FormatLibraryTest, ReturnsLibraryString) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            string s = format("x={} y={}", 7, -3);
            if (s.view() != sv("x=7 y=-3")) { return 1; }
            s.destroy();
            return 0;
        }
    )", "fmtlib01.cdd"), 0);
}

TEST_F(FormatLibraryTest, FormatsViewAndCustomView) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        struct V { const char* data; usize len; };
        int32 main() {
            string_view v = sv("ab");
            string a = format("{}", v);
            if (a.view() != sv("ab")) { return 1; }
            a.destroy();

            V c;
            c.data = "a\0b";
            c.len = 3;
            string b = format("{}", c);
            if (b.len != 3) { return 2; }
            if (b[1] != 0) { return 3; }
            b.destroy();
            return 0;
        }
    )", "fmtlib02.cdd"), 0);
}

TEST_F(FormatLibraryTest, DynamicViewFormat) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            string_view f = sv("{}-{}");
            string s = format(f, 1, 2);
            if (s.view() != sv("1-2")) { return 1; }
            s.destroy();
            return 0;
        }
    )", "fmtlib03.cdd"), 0);
}

TEST_F(FormatLibraryTest, IntSpecs) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            string s = format("{:x} {:X} {:o} {:b}", 255, 255, 8, 5);
            defer s.destroy();
            if (s.view() != sv("ff FF 10 101")) { return 1; }
            return 0;
        }
    )", "fmtlib_int.cdd"), 0);
}

TEST_F(FormatLibraryTest, Empty) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            string s = format("");
            defer s.destroy();
            return s.len == 0 ? 0 : 1;
        }
    )", "fmtlib_empty.cdd"), 0);
}

TEST_F(FormatLibraryTest, WidthAlignAndFill) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            string a = format("[{:02}:{:02}]", 5, 45);
            defer a.destroy();
            if (a.view() != sv("[05:45]")) { return 1; }
            string b = format("{:>5}|{:<5}|", 42, 42);
            defer b.destroy();
            if (b.view() != sv("   42|42   |")) { return 2; }
            string c = format("{:^5}|", 42);
            defer c.destroy();
            if (c.view() != sv(" 42  |")) { return 3; }
            string d = format("{:*<5}", 42);
            defer d.destroy();
            if (d.view() != sv("42***")) { return 4; }
            return 0;
        }
    )", "fmtlib_width.cdd"), 0);
}

TEST_F(FormatLibraryTest, FloatPrecision) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            string s = format("{:.2f} {:e}", 3.14159, 31415.926);
            defer s.destroy();
            if (s.view() != sv("3.14 3.141593e+04")) { return 1; }
            return 0;
        }
    )", "fmtlib_float.cdd"), 0);
}

TEST_F(FormatLibraryTest, StringArgsAndNul) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            string s = format("s={} t={}", "ab", "cd");
            defer s.destroy();
            if (s.view() != sv("s=ab t=cd")) { return 1; }

            string b = string::new(sv("a"));
            defer b.destroy();
            b.push((char)0);
            b.push('b');
            string t = format("{}", b);
            defer t.destroy();
            if (t.len != 3) { return 2; }
            if (t[1] != 0) { return 3; }
            return 0;
        }
    )", "fmtlib_str.cdd"), 0);
}

TEST_F(FormatLibraryTest, ToStringMethod) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        class P { public: int32 x; public: const char* to_string() { return "P!"; } };
        int32 main() {
            P p;
            string s = format("{}", p);
            defer s.destroy();
            if (s.view() != sv("P!")) { return 1; }
            return 0;
        }
    )", "fmtlib_tostr.cdd"), 0);
}

TEST_F(FormatLibraryTest, Escapes) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            string s = format("{{a}}");
            defer s.destroy();
            if (s.view() != sv("{a}")) { return 1; }
            return 0;
        }
    )", "fmtlib_esc.cdd"), 0);
}

TEST_F(FormatLibraryTest, DynamicSpecsIgnoredAndExtraArgs) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            string_view f = sv("{:x}");
            string s = format(f, 10);
            defer s.destroy();
            if (s.view() != sv("10")) { return 1; }
            string_view g = sv("{} {}");
            string t = format(g, 1);
            defer t.destroy();
            if (t.view() != sv("1 ")) { return 2; }
            return 0;
        }
    )", "fmtlib_dyn.cdd"), 0);
}

TEST_F(FormatLibraryTest, LargeAndClamp) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        class Big { public: int32 v; public: const char* to_string() { return "0123456789012345678901234567890123456789012345678901234567890123456789"; } };
        int32 main() {
            string s = format("{} {} {} {} {} {} {} {} {} {}",
                              1, 2, 3, 4, 5, 6, 7, 8, 9, 10);
            defer s.destroy();
            if (s.view() != sv("1 2 3 4 5 6 7 8 9 10")) { return 1; }
            Big big;
            string_view f = sv("[{}]");
            string t = format(f, big);
            defer t.destroy();
            if (t.len != 72) { return 2; }
            if (t[0] != '[' || t[71] != ']' || t[70] != '9') { return 3; }
            return 0;
        }
    )", "fmtlib_large.cdd"), 0);
}
