// Char-view formatting: any aggregate with data+len fields formats as bytes.

#include <gtest/gtest.h>

#include "frontend/Lexer.h"
#include "frontend/Parser.h"
#include "sema/SemanticAnalyzer.h"
#include "codegen/CodegenContext.h"
#include "support/Log.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/ExecutionEngine/Orc/LLJIT.h"
#include "llvm/ExecutionEngine/Orc/ThreadSafeModule.h"
#include "llvm/ExecutionEngine/Orc/JITTargetMachineBuilder.h"

#include <spdlog/spdlog.h>

#include "TestHarness.h"

class CharViewFormatE2E : public ::testing::Test {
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

static int runSource(const std::string& source, const std::string& filename) {
    Lexer lexer(filename, source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto ast = parser.parse();
    if (!ast) return -1;

    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    if (!analyzer.getErrors().empty()) {
        for (auto& err : analyzer.getErrors())
            ADD_FAILURE() << "Semantic error: " << err.format();
        return -1;
    }

    CodegenContext ctx;
    ctx.setSourceFile(filename);
    ast->codegen(ctx);
    ctx.finalizeDebugInfo();

    std::string ve;
    llvm::raw_string_ostream vs(ve);
    if (llvm::verifyModule(ctx.getModule(), &vs)) {
        vs.flush();
        ADD_FAILURE() << "Module verification failed: " << ve;
        return -1;
    }

    auto jtmb = llvm::orc::JITTargetMachineBuilder::detectHost();
    if (!jtmb) return -1;
    auto jit = llvm::orc::LLJITBuilder()
                   .setJITTargetMachineBuilder(std::move(*jtmb))
                   .create();
    if (!jit) return -1;
    auto ts = llvm::orc::ThreadSafeModule(ctx.takeModule(), ctx.takeContext());
    if (auto e = (*jit)->addIRModule(std::move(ts))) return -1;
    auto sym = (*jit)->lookup("main");
    if (!sym) return -1;
    return ((int (*)())(intptr_t)sym->getValue())();
}

static std::string compileIR(const std::string& source, const std::string& filename) {
    Lexer lexer(filename, source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto ast = parser.parse();
    if (!ast) return "";
    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    if (!analyzer.getErrors().empty()) return "";
    CodegenContext ctx;
    ctx.setSourceFile(filename);
    ast->codegen(ctx);
    std::string ir;
    llvm::raw_string_ostream os(ir);
    ctx.getModule().print(os, nullptr);
    return ir;
}

static bool semaRejects(const std::string& source, const std::string& filename) {
    Lexer lexer(filename, source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto ast = parser.parse();
    if (!ast || !parser.getErrors().empty()) return true;
    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    return !analyzer.getErrors().empty();
}

TEST_F(CharViewFormatE2E, PrintAndFormatNulSafe) {
    EXPECT_EQ(cdd_test::runSourceWithImports(R"(
        import std.string;
        struct V { const char* data; usize len; };
        int32 main() {
            V v;
            v.data = "a\0b";
            v.len = 3;
            string s = format("{}", v);
            defer s.destroy();
            if (s.len != 3) { return 1; }
            if (s[0] != 'a') { return 2; }
            if (s[1] != 0) { return 3; }
            if (s[2] != 'b') { return 4; }
            println("{}", v);
            return 0;
        }
    )", "charview1.cdd"), 0);
}

TEST_F(CharViewFormatE2E, RejectsAggregateWithoutLen) {
    auto result = cdd_test::analyzeSourceWithImports(R"(
        import std.string;
        struct W { const char* data; };
        int32 main() { W w; string s = format("{}", w); return 0; }
    )", "charview_bad.cdd");
    EXPECT_TRUE(result.hasErrors);
}

TEST_F(CharViewFormatE2E, PanicViewCompiles) {
    std::string ir = compileIR(R"(
        struct V { const char* data; usize len; };
        int32 main() {
            V v; v.data = "x"; v.len = 1;
            panic(v);
            return 0;
        }
    )", "charview_panic.cdd");
    ASSERT_FALSE(ir.empty());
}


TEST_F(CharViewFormatE2E, PrintViewWritesBytesNotNulTerminated) {
    std::string ir = cdd_test::compileIRWithImports(R"(
        import std.string;
        struct V { const char* data; usize len; };
        int32 main() {
            V v;
            v.data = "a\0b";
            v.len = 3;
            println("{}", v);
            return 0;
        }
    )", "charview_print_bytes.cdd");
    ASSERT_FALSE(ir.empty());
    EXPECT_NE(ir.find("fwrite"), std::string::npos);
}

TEST_F(CharViewFormatE2E, PanicViewWritesBytesNotNulTerminated) {
    std::string ir = cdd_test::compileIRWithImports(R"(
        import std.string;
        struct V { const char* data; usize len; };
        int32 main() {
            V v;
            v.data = "a\0b";
            v.len = 3;
            panic(v);
            return 0;
        }
    )", "charview_panic_bytes.cdd");
    ASSERT_FALSE(ir.empty());
    EXPECT_NE(ir.find("fwrite"), std::string::npos);
}
