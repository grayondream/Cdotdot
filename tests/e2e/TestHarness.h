#pragma once

// Shared e2e harness for sources that import modules with exported types.
// Exported types must be registered BEFORE parsing the importer, so this uses
// preloadImports (the post-parse processImports alone is too late for types).

#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "ast/Decl.h"
#include "codegen/CodegenContext.h"
#include "driver/ModuleLoader.h"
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

namespace cdd_test {

struct AnalyzeResult {
    bool hasErrors = false;
    std::vector<std::string> errors;
};

inline bool prepareWithImports(const std::string& source,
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

inline int runSourceWithImports(const std::string& source,
                                const std::string& filename) {
    std::unique_ptr<TranslationUnitAST> ast;
    std::vector<std::string> errors;
    if (!prepareWithImports(source, filename, ast, errors)) return -1;

    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    if (!analyzer.getErrors().empty()) return -1;

    CodegenContext ctx;
    ctx.setSourceFile(filename);
    ast->codegen(ctx);
    ctx.finalizeDebugInfo();

    std::string ve;
    llvm::raw_string_ostream vs(ve);
    if (llvm::verifyModule(ctx.getModule(), &vs)) return -1;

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

inline AnalyzeResult analyzeSourceWithImports(const std::string& source,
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

inline std::string compileIRWithImports(const std::string& source,
                                        const std::string& filename) {
    std::unique_ptr<TranslationUnitAST> ast;
    std::vector<std::string> errors;
    if (!prepareWithImports(source, filename, ast, errors)) return "";

    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    if (!analyzer.getErrors().empty()) return "";

    CodegenContext ctx;
    ctx.setSourceFile(filename);
    ast->codegen(ctx);
    ctx.finalizeDebugInfo();

    std::string ve;
    llvm::raw_string_ostream vs(ve);
    if (llvm::verifyModule(ctx.getModule(), &vs)) return "";
    std::string ir;
    llvm::raw_string_ostream os(ir);
    ctx.getModule().print(os, nullptr);
    return ir;
}

} // namespace cdd_test
