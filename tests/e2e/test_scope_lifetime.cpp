#include <gtest/gtest.h>

#include "TestHarness.h"

#include <spdlog/spdlog.h>

#include "llvm/Support/TargetSelect.h"

// A deferred action may keep its declaring lexical Scope alive after the block
// has been popped (switch case locals, nested blocks). Those retired scopes
// must be reclaimed when the owning function/lambda finishes codegen rather
// than accumulating for the lifetime of the CodegenContext.
TEST(ScopeLifetime, FunctionAndLambdaScopesAreReleased) {
    std::unique_ptr<TranslationUnitAST> ast;
    std::vector<std::string> errors;
    ASSERT_TRUE(cdd_test::prepareWithImports(R"(
        int32 helper(int32 x) {
            {
                int32 y = x;
                return y;
            }
        }

        int32 main() {
            int32 a = 1;
            auto f = [&]() {
                int32 z = a;
                return z;
            };
            {
                int32 b = f();
                a = b;
            }
            return helper(a);
        }
    )", "scope_lifetime.cdd", ast, errors)) << (errors.empty() ? "" : errors[0]);

    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    ASSERT_TRUE(analyzer.getErrors().empty());

    CodegenContext ctx;
    ctx.setSourceFile("scope_lifetime.cdd");
    ast->codegen(ctx);
    ctx.finalizeDebugInfo();

    EXPECT_EQ(ctx.retiredScopeCount(), 0u);
}

// The hard lifetime case: a switch case-local Scope is retired before the
// switch cleanup runs. The deferred action generated in that cleanup creates a
// lambda and a local record method, both of which must still resolve `x` from
// the retired declaring Scope. Inner function/lambda release must not free it.
TEST(ScopeLifetime, DeferredActionKeepsForcedScopeAlive) {
    const std::string source = R"(
        int32 g = 0;

        int32 main() {
            switch (0) {
                case 0:
                    int32 x = 5;
                    defer {
                        auto f = [&]() -> int32 { return x; };
                        struct Local {
                            int32 v;
                            int32 get() { return v; }
                        };
                        Local l;
                        l.v = x;
                        g = g + f() + l.get();
                    }
                case 1:
                    break;
            }
            return g == 10 ? 0 : 1;
        }
    )";

    std::unique_ptr<TranslationUnitAST> ast;
    std::vector<std::string> errors;
    ASSERT_TRUE(cdd_test::prepareWithImports(source, "scope_forced_lifetime.cdd",
                                             ast, errors))
        << (errors.empty() ? "" : errors[0]);
    SemanticAnalyzer analyzer;
    analyzer.analyze(*ast);
    ASSERT_TRUE(analyzer.getErrors().empty());

    CodegenContext ctx;
    ctx.setSourceFile("scope_forced_lifetime.cdd");
    ast->codegen(ctx);
    ctx.finalizeDebugInfo();

    EXPECT_NE(ctx.getModule().getFunction("main"), nullptr);
    EXPECT_EQ(ctx.retiredScopeCount(), 0u);

    static bool llvmInitialized = false;
    if (!llvmInitialized) {
        llvm::InitializeAllTargetInfos();
        llvm::InitializeAllTargets();
        llvm::InitializeAllTargetMCs();
        llvm::InitializeAllAsmParsers();
        llvm::InitializeAllAsmPrinters();
        llvmInitialized = true;
    }

    std::string verifyError;
    llvm::raw_string_ostream vs(verifyError);
    ASSERT_FALSE(llvm::verifyModule(ctx.getModule(), &vs)) << verifyError;

    auto jtmb = llvm::orc::JITTargetMachineBuilder::detectHost();
    ASSERT_TRUE(static_cast<bool>(jtmb));
    auto jit = llvm::orc::LLJITBuilder()
                   .setJITTargetMachineBuilder(std::move(*jtmb))
                   .create();
    ASSERT_TRUE(static_cast<bool>(jit));
    auto ts = llvm::orc::ThreadSafeModule(ctx.takeModule(), ctx.takeContext());
    ASSERT_FALSE(static_cast<bool>((*jit)->addIRModule(std::move(ts))));
    auto sym = (*jit)->lookup("main");
    ASSERT_TRUE(static_cast<bool>(sym));
    EXPECT_EQ(((int (*)())(intptr_t)sym->getValue())(), 0);
}
