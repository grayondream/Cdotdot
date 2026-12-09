// Plain string literals are const char*; library views require sv(...).

#include <gtest/gtest.h>

#include "TestHarness.h"

#include <spdlog/spdlog.h>

namespace {

class StringLiteralE2E : public ::testing::Test {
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

TEST_F(StringLiteralE2E, LiteralIsConstCharPointer) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        int32 main() {
            const char* p = "abc";
            if (p[0] != 'a') { return 1; }
            if (p[3] != 0) { return 2; }
            return 0;
        }
    )", "lit1.cdd"), 0);
}

TEST_F(StringLiteralE2E, NoImplicitLiteralToLibraryView) {
    auto result = cdd_test::analyzeSourceWithImports(R"(
        import std.string;
        int32 main() { string_view v = "abc"; return 0; }
    )", "lit_bad1.cdd");
    EXPECT_TRUE(result.hasErrors);
}

TEST_F(StringLiteralE2E, LibraryViewFromLiteral) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            string_view v = sv("abc");
            if (v.len != 3) { return 1; }
            return 0;
        }
    )", "lit2.cdd"), 0);
}

TEST_F(StringLiteralE2E, RangeForOnLibraryStructRejected) {
    auto result = cdd_test::analyzeSourceWithImports(R"(
        import std.string;
        int32 main() {
            string_view v = sv("abc");
            for (char c : v) { }
            return 0;
        }
    )", "lit_bad2.cdd");
    EXPECT_TRUE(result.hasErrors);
}

TEST_F(StringLiteralE2E, SliceSyntaxOnLibraryStructRejected) {
    auto result = cdd_test::analyzeSourceWithImports(R"(
        import std.string;
        int32 main() {
            string_view v = sv("abc");
            string_view t = v[0:1];
            return 0;
        }
    )", "lit_bad3.cdd");
    EXPECT_TRUE(result.hasErrors);
}

TEST_F(StringLiteralE2E, PrintConstCharPointer) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        int32 main() {
            println("{}", "lit");
            print("{}x", "ab");
            return 0;
        }
    )", "lit4.cdd"), 0);
}


TEST_F(StringLiteralE2E, LogicalOpsTruthinessAndShortCircuit) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        int32 calls = 0;
        int32 side() { calls = calls + 1; return 1; }
        int32 main() {
            int32 bad = 0;
            int32 a = 8192;
            int32 b = 4;
            if (!(a && b)) { bad = bad + 1; }
            if (a && 0) { bad = bad + 2; }
            int32 z = 0;
            if (z && side()) { bad = bad + 4; }
            if (calls != 0) { bad = bad + 8; }
            if (!(a && side())) { bad = bad + 16; }
            if (calls != 1) { bad = bad + 32; }
            if (!(z || side())) { bad = bad + 64; }
            if (calls != 2) { bad = bad + 128; }
            if (a || side()) { }
            if (calls != 2) { bad = bad + 256; }
            return bad;
        }
    )", "logic1.cdd"), 0);
}

TEST_F(StringLiteralE2E, LogicalOpsBlockProducingRhs) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        int32 main() {
            int32 bad = 0;
            int32 a = 8192;
            string_view s = sv("x");
            if (!(a && s == sv("x"))) { bad = bad + 1; }
            if (a && s != sv("x")) { bad = bad + 2; }
            int32 b = 1;
            int32 c = 0;
            if (!(a && (b || c))) { bad = bad + 4; }
            if (c && (b || c)) { bad = bad + 8; }
            if (!(a && s == sv("x") && b == 1)) { bad = bad + 16; }
            return bad;
        }
    )", "logic2.cdd"), 0);
}
