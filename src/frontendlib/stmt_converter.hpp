// SPDX-License-Identifier: MIT
// Statement symbolic conversion: slang::ast::Statement -> SSA Env / IR updates.
#pragma once

#include "ast_converter_base.hpp"
#include "ir.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace slang::ast {
class CaseStatement;
class ConditionalStatement;
class Expression;
class ExpressionStatement;
class Statement;
class VariableDeclStatement;
} // namespace slang::ast

namespace formalrnm::frontend {

class AssertionConverter;
class ExprConverter;

class StmtConverter final : public AstConverterBase {
public:
    StmtConverter(ConvertContext& ctx, ExprConverter& exprConverter,
                  AssertionConverter& assertionConverter);

    std::string_view converterName() const override { return "StmtConverter"; }

    void convert(const slang::ast::Statement& stmt, ConvertContext::Env& blockingEnv,
                 ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond, bool isSequential,
                 const std::string& label = {});

private:
    struct CaseBranch {
        ir::ExprPtr cond;
        const slang::ast::Statement* stmt = nullptr;
    };

    void convertVarDecl(const slang::ast::VariableDeclStatement& decl,
                        ConvertContext::Env& blockingEnv);
    void convertExprStmt(const slang::ast::ExpressionStatement& es,
                         ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                         bool isSequential);
    void convertConditional(const slang::ast::ConditionalStatement& cs,
                            ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                            const ir::ExprPtr& pathCond, bool isSequential);
    void convertCase(const slang::ast::CaseStatement& cs, ConvertContext::Env& blockingEnv,
                     ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond, bool isSequential);
    void convertCaseBranches(const std::vector<CaseBranch>& branches, size_t idx,
                             const slang::ast::Statement* defStmt,
                             ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                             const ir::ExprPtr& pathCond, bool isSequential);

    void writeTarget(const slang::ast::Expression& lhs, const ir::ExprPtr& rhs,
                     ConvertContext::Env& blockingEnv, ConvertContext::Env& targetEnv);
    void mergeEnvs(const ir::ExprPtr& cond, const ConvertContext::Env& thenEnv,
                   const ConvertContext::Env& elseEnv, ConvertContext::Env& outEnv,
                   const ConvertContext::Env& fallbackReadEnv);

    ExprConverter& exprConverter_;
    AssertionConverter& assertionConverter_;
};

} // namespace formalrnm::frontend
