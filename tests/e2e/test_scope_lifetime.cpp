#include <gtest/gtest.h>

#include "TestHarness.h"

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
