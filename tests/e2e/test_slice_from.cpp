// slice_from/slice_data: generic pointer+len <-> slice builtins.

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

class SliceFromE2E : public ::testing::Test {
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
    if (!ast) {
        ADD_FAILURE() << "Parse failed";
        return -1;
    }

    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    if (!analyzer.getErrors().empty()) {
        for (auto& err : analyzer.getErrors()) {
            ADD_FAILURE() << "Semantic error: " << err.format();
        }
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

static std::vector<std::string> semaErrors(const std::string& source,
                                           const std::string& filename) {
    Lexer lexer(filename, source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto ast = parser.parse();
    std::vector<std::string> errors;
    if (!ast) {
        errors.push_back("parse failed");
        return errors;
    }
    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    for (auto& err : analyzer.getErrors()) errors.push_back(err.format());
    return errors;
}

TEST_F(SliceFromE2E, FromPointerAndData) {
    EXPECT_EQ(runSource(R"(
        int32 main() {
            int32 a[3] = {10, 20, 30};
            int32[] s = slice_from(&a[0], 3);
            if (s.len != 3) { return 1; }
            if (s[1] != 20) { return 2; }
            int32* p = slice_data(s);
            p[1] = 21;
            if (a[1] != 21) { return 3; }
            int32[] empty = slice_from((int32*)nullptr, 0);
            if (empty.len != 0) { return 4; }
            if (slice_data(empty) != nullptr) { return 5; }
            return 0;
        }
    )", "slice_from1.cdd"), 0);
}

TEST_F(SliceFromE2E, FromArrayDecays) {
    EXPECT_EQ(runSource(R"(
        int32 main() {
            int32 a[2] = {7, 8};
            int32[] s = slice_from(a, 2);
            if (s.len != 2 || s[0] != 7 || s[1] != 8) { return 1; }
            return 0;
        }
    )", "slice_from2.cdd"), 0);
}

TEST_F(SliceFromE2E, RejectsNonPointer) {
    auto errors = semaErrors(R"(
        int32 main() { int32[] s = slice_from(3, 1); return 0; }
    )", "slice_from_bad.cdd");
    ASSERT_FALSE(errors.empty());
}

TEST_F(SliceFromE2E, RejectsNonSliceData) {
    auto errors = semaErrors(R"(
        int32 main() { int32* p = slice_data(3); return 0; }
    )", "slice_data_bad.cdd");
    ASSERT_FALSE(errors.empty());
}
