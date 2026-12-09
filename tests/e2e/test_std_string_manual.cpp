// Manual std.string types: string_view/string, explicit ownership.

#include <gtest/gtest.h>

#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "ast/Decl.h"
#include "codegen/CodegenContext.h"
#include "driver/ModuleLoader.h"
#include "driver/StdPrelude.h"
#include "frontend/Lexer.h"
#include "frontend/Parser.h"
#include "sema/SemanticAnalyzer.h"
#include "support/Log.h"

#include "llvm/ExecutionEngine/Orc/JITTargetMachineBuilder.h"
#include "llvm/ExecutionEngine/Orc/LLJIT.h"
#include "llvm/ExecutionEngine/Orc/ThreadSafeModule.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/raw_ostream.h"

#include <spdlog/spdlog.h>

namespace {

class StdStringManualTest : public ::testing::Test {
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

struct AnalyzeResult {
    bool hasErrors = false;
    std::vector<std::string> errors;
};

static bool prepareWithImports(const std::string& source,
                               const std::string& filename,
                               std::unique_ptr<TranslationUnitAST>& ast,
                               std::vector<std::string>& errors) {
    Lexer lexer(filename, source);
    auto tokens = lexer.tokenize();
    for (auto& d : lexer.getDiagnostics()) errors.push_back(d.format());
    if (!errors.empty()) return false;

    cdd::ModuleSearchPaths paths{{STD_DIR}};
    std::set<std::string> loaded;
    std::vector<std::unique_ptr<DeclAST>> importedDecls;
    cdd::preloadImports(cdd::collectImportSpecifiers(tokens), ".", paths, loaded,
                        importedDecls, errors);
    if (!errors.empty()) return false;

    Parser parser(tokens);
    ast = parser.parse();
    if (!ast) {
        errors.push_back("parse failed");
        return false;
    }
    if (!importedDecls.empty()) {
        ast->declarations.insert(
            ast->declarations.begin(),
            std::make_move_iterator(importedDecls.begin()),
            std::make_move_iterator(importedDecls.end()));
    }
    cdd::processImports(*ast, ".", paths, loaded, errors);
    return errors.empty();
}

static int runWithImports(const std::string& source, const std::string& filename) {
    std::unique_ptr<TranslationUnitAST> ast;
    std::vector<std::string> errors;
    if (!prepareWithImports(source, filename, ast, errors)) {
        for (auto& e : errors) llvm::errs() << "import: " << e << "\n";
        return -1;
    }

    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    if (!analyzer.getErrors().empty()) {
        for (auto& e : analyzer.getErrors())
            llvm::errs() << "sema: " << e.format() << "\n";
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
        llvm::errs() << "verify: " << ve << "\n";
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

static AnalyzeResult analyzeWithImports(const std::string& source,
                                        const std::string& filename) {
    AnalyzeResult out;
    std::unique_ptr<TranslationUnitAST> ast;
    if (!prepareWithImports(source, filename, ast, out.errors)) {
        out.hasErrors = true;
        return out;
    }
    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    for (auto& err : analyzer.getErrors()) out.errors.push_back(err.format());
    out.hasErrors = !out.errors.empty();
    return out;
}

static std::string compileIRWithImports(const std::string& source,
                                        const std::string& filename) {
    std::unique_ptr<TranslationUnitAST> ast;
    std::vector<std::string> errors;
    if (!prepareWithImports(source, filename, ast, errors)) {
        for (auto& e : errors) llvm::errs() << "import: " << e << "\n";
        return "";
    }

    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    if (!analyzer.getErrors().empty()) {
        for (auto& e : analyzer.getErrors())
            llvm::errs() << "sema: " << e.format() << "\n";
        return "";
    }

    CodegenContext ctx;
    ctx.setSourceFile(filename);
    ast->codegen(ctx);
    ctx.finalizeDebugInfo();

    std::string ve;
    llvm::raw_string_ostream vs(ve);
    if (llvm::verifyModule(ctx.getModule(), &vs)) {
        vs.flush();
        llvm::errs() << "verify: " << ve << "\n";
        return "";
    }
    std::string ir;
    llvm::raw_string_ostream os(ir);
    ctx.getModule().print(os, nullptr);
    return ir;
}

} // namespace

TEST_F(StdStringManualTest, ViewBasicsExec) {
    EXPECT_EQ(runWithImports(R"(
        import std.string;
        int32 main() {
            string_view v = sv("hello");
            if (v.len != 5) { return 1; }
            if (v.data[0] != 'h') { return 2; }
            if (v.char_at(1) != 'e') { return 3; }
            if (v.char_count() != 5) { return 4; }
            if (v.sub(1, 3) != sv("el")) { return 5; }
            if (v.find(sv("ll")) != 2) { return 6; }
            if (v.rfind(sv("l")) != 3) { return 7; }
            if (v[0] != 'h') { return 8; }
            if (!(v == sv("hello"))) { return 9; }
            if (!(v == "hello")) { return 10; }
            if (v.find(sv("")) != 0) { return 11; }
            if (v.rfind(sv("")) != 5) { return 12; }
            string_view e = sv("", 0);
            if (e.len != 0 || e != sv("")) { return 13; }
            if (v.sub(2, 2).len != 0) { return 14; }
            if (sv("hello").sub(1, 3) != sv("el")) { return 15; }
            string_view w = sv("abc").sub(0, 2);
            if (w != sv("ab")) { return 16; }
            return 0;
        }
    )", "svlib01.cdd"), 0);
}

TEST_F(StdStringManualTest, ViewUtf8Exec) {
    EXPECT_EQ(runWithImports(R"(
        import std.string;
        int32 main() {
            string_view v = sv("h\xc3\xa9llo");
            if (v.len != 6) { return 1; }
            if (v.char_count() != 5) { return 2; }
            if (v.char_len_at(0) != 1) { return 3; }
            if (v.char_len_at(1) != 2) { return 4; }
            return 0;
        }
    )", "svlib02.cdd"), 0);
}

TEST_F(StdStringManualTest, ViewCharsRangeFor) {
    EXPECT_EQ(runWithImports(R"(
        import std.string;
        int32 main() {
            string_view v = sv("abc");
            int32 n = 0;
            for (char c : v.chars()) { n = n + 1; }
            return n == 3 ? 0 : 1;
        }
    )", "svlib03.cdd"), 0);
}


TEST_F(StdStringManualTest, StringBasicsExec) {
    EXPECT_EQ(runWithImports(R"(
        import std.string;
        int32 main() {
            string s = string::new(sv("ab"));
            s.append(sv("cd"));
            s.push('!');
            if (s.len != 5) { return 1; }
            if (s[0] != 'a' || s[4] != '!') { return 2; }
            if (s.c_str()[5] != 0) { return 3; }
            if (s.capacity() < 5) { return 4; }
            if (s.view() != sv("abcd!")) { return 5; }
            if (s.sub(1, 3) != sv("bc")) { return 6; }
            if (s.find(sv("cd")) != 2) { return 7; }
            if (s.rfind(sv("!")) != 4) { return 8; }
            if (s.char_count() != 5) { return 9; }
            int32 n = 0;
            for (char c : s.chars()) { n = n + 1; }
            if (n != 5) { return 10; }
            s.destroy();
            if (s.len != 0 || s.cap != 0 || s.data != nullptr) { return 11; }
            s.destroy();
            return 0;
        }
    )", "strlib01.cdd"), 0);
}

TEST_F(StdStringManualTest, StringCloneIndependent) {
    EXPECT_EQ(runWithImports(R"(
        import std.string;
        int32 main() {
            string a = string::new(sv("x"));
            string b = a.clone();
            if (a.data == b.data) { return 1; }
            a.destroy();
            if (b.view() != sv("x")) { return 2; }
            b.destroy();
            return 0;
        }
    )", "strlib02.cdd"), 0);
}

TEST_F(StdStringManualTest, StringCopyIsShallowAndUserOwned) {
    EXPECT_EQ(runWithImports(R"(
        import std.string;
        int32 main() {
            string a = string::new(sv("x"));
            string b = a;
            if (a.data != b.data || b.len != 1) { return 1; }
            a.destroy();
            // b still points at the freed buffer: clear the header, don't destroy.
            b.data = nullptr;
            b.len = 0;
            b.cap = 0;
            return 0;
        }
    )", "strlib03.cdd"), 0);
}

TEST_F(StdStringManualTest, StringSelfAppend) {
    EXPECT_EQ(runWithImports(R"(
        import std.string;
        int32 main() {
            string s = string::new(sv("ab"));
            s.append(s.view());
            if (s.view() != sv("abab")) { return 1; }
            s.push('c');
            if (s.view() != sv("ababc")) { return 2; }
            s.destroy();
            return 0;
        }
    )", "strlib04.cdd"), 0);
}

TEST_F(StdStringManualTest, StringNoImplicitCString) {
    auto result = analyzeWithImports(R"(
        import std.string;
        int32 main() {
            string s = string::new(sv("x"));
            const char* p = s;
            return 0;
        }
    )", "strlib_bad1.cdd");
    EXPECT_TRUE(result.hasErrors);
}


TEST_F(StdStringManualTest, SplitLibraryExec) {
    EXPECT_EQ(runWithImports(R"(
        import std.string;
        int32 main() {
            string_view[] parts = std::split(sv("a,b,c"), sv(","));
            if (parts.len != 3) { return 1; }
            if (parts[0] != sv("a")) { return 2; }
            if (parts[1] != sv("b")) { return 3; }
            if (parts[2] != sv("c")) { return 4; }
            std::split_destroy(parts);

            string_view[] tail = std::split(sv("a,"), sv(","));
            if (tail.len != 2) { return 5; }
            if (tail[1].len != 0) { return 6; }
            std::split_destroy(tail);

            string_view[] noSep = std::split("abc", ",");
            if (noSep.len != 1) { return 7; }
            if (noSep[0] != sv("abc")) { return 8; }
            std::split_destroy(noSep);
            return 0;
        }
    )", "splitlib01.cdd"), 0);
}

TEST_F(StdStringManualTest, SplitEmptySepCompilesPanic) {
    std::string ir = compileIRWithImports(R"(
        import std.string;
        int32 main() {
            string e = string::new(sv(""));
            string_view[] p = std::split(sv("a"), e.view());
            std::split_destroy(p);
            return 0;
        }
    )", "splitlib_empty.cdd");
    ASSERT_FALSE(ir.empty());
}

TEST_F(StdStringManualTest, RejectsLiteralToView) {
    auto result = analyzeWithImports(R"(
        import std.string;
        int32 main() { string_view v = "abc"; return 0; }
    )", "svlib_bad1.cdd");
    EXPECT_TRUE(result.hasErrors);
}

TEST_F(StdStringManualTest, CheckedInvalidCompilesPanicPath) {
    std::string ir = compileIRWithImports(R"(
        import std.string;
        int32 main() {
            char b[2];
            b[0] = (char)0xFF;
            b[1] = 0;
            string_view v = sv_checked(&b[0]);
            return 0;
        }
    )", "svlib_checked.cdd");
    ASSERT_FALSE(ir.empty());
}

TEST_F(StdStringManualTest, SubBoundsCompilesPanicPath) {
    std::string ir = compileIRWithImports(R"(
        import std.string;
        int32 main() {
            string_view v = sv("abc");
            string_view t = v.sub(2, 1);
            return 0;
        }
    )", "svlib_subbad.cdd");
    ASSERT_FALSE(ir.empty());
}
