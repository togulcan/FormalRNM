// SPDX-License-Identifier: MIT
// Statement symbolic conversion: slang::ast::Statement -> SSA Env / IR updates.
#pragma once

#include "ast_converter_base.hpp"
#include "ir.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace slang::ast {
class CaseStatement;
class ConditionalStatement;
class Expression;
class ExpressionStatement;
class ForeachLoopStatement;
class ForLoopStatement;
class RepeatLoopStatement;
class ReturnStatement;
class Statement;
class SubroutineSymbol;
class Type;
class VariableDeclStatement;
} // namespace slang::ast

namespace formalrnm::frontend {

class AssertionConverter;
class ExprConverter;

class StmtConverter final : public AstConverterBase {
public:
    using LeafValueList = ConvertContext::LeafValueList;

    struct ReturnState {
        const slang::ast::Type* returnType = nullptr;
        ir::ExprPtr returned; ///< 1-bit guard tracking whether a return has executed.
        LeafValueList value;  ///< Flattened leaf return value.
    };

    StmtConverter(ConvertContext& ctx, ExprConverter& exprConverter,
                  AssertionConverter& assertionConverter);

    std::string_view converterName() const override { return "StmtConverter"; }

    void convert(const slang::ast::Statement& stmt, ConvertContext::Env& blockingEnv,
                 ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond, bool isSequential,
                 const std::string& label = {}, ReturnState* retState = nullptr);

    LeafValueList convertFunctionCall(const slang::ast::SubroutineSymbol& sub,
                                      const std::vector<LeafValueList>& argValues);
    LeafValueList convertResolutionFunction(const slang::ast::SubroutineSymbol& resolver,
                                            const std::vector<LeafValueList>& driverValues);

    /// Signals whose previous value was carried through some path of the converted statements
    /// (not assigned on all paths, or only partially assigned).
    void clearHeldSignals() { heldSignals_.clear(); }
    bool wasHeld(ir::SignalId id) const { return heldSignals_.contains(id); }

private:
    struct CaseBranch {
        ir::ExprPtr cond;
        const slang::ast::Statement* stmt = nullptr;
    };

    void convertGuardedForReturn(const slang::ast::Statement& stmt,
                                 ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                                 const ir::ExprPtr& pathCond, bool isSequential,
                                 ReturnState* retState);
    void convertVarDecl(const slang::ast::VariableDeclStatement& decl,
                        ConvertContext::Env& blockingEnv);
    void convertExprStmt(const slang::ast::ExpressionStatement& es,
                         ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                         bool isSequential);
    void convertStepExpr(const slang::ast::Expression& expr, ConvertContext::Env& blockingEnv,
                         ConvertContext::Env& nbaEnv, bool isSequential);
    void convertConditional(const slang::ast::ConditionalStatement& cs,
                            ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                            const ir::ExprPtr& pathCond, bool isSequential, ReturnState* retState);
    void convertCase(const slang::ast::CaseStatement& cs, ConvertContext::Env& blockingEnv,
                     ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond, bool isSequential,
                     ReturnState* retState);
    void convertCaseBranches(const std::vector<CaseBranch>& branches, size_t idx,
                             const slang::ast::Statement* defStmt,
                             ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                             const ir::ExprPtr& pathCond, bool isSequential, ReturnState* retState);
    void convertForLoop(const slang::ast::ForLoopStatement& fl, ConvertContext::Env& blockingEnv,
                        ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond, bool isSequential,
                        ReturnState* retState);
    void convertForeachLoop(const slang::ast::ForeachLoopStatement& fl,
                            ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                            const ir::ExprPtr& pathCond, bool isSequential, ReturnState* retState);
    void convertForeachDim(const slang::ast::ForeachLoopStatement& fl, size_t dimIdx,
                           ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                           const ir::ExprPtr& pathCond, bool isSequential, ReturnState* retState);
    void convertRepeatLoop(const slang::ast::RepeatLoopStatement& rl,
                           ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                           const ir::ExprPtr& pathCond, bool isSequential, ReturnState* retState);
    void convertReturn(const slang::ast::ReturnStatement& rs, ConvertContext::Env& blockingEnv,
                       ReturnState* retState);
    LeafValueList executeFunctionBody(const slang::ast::SubroutineSymbol& sub,
                                      ConvertContext::Env& fnEnv);

    void writeTarget(const slang::ast::Expression& lhs, const ir::ExprPtr& rhs,
                     ConvertContext::Env& blockingEnv, ConvertContext::Env& targetEnv);
    void writeAggregateTarget(const slang::ast::Expression& lhs, const LeafValueList& values,
                              ConvertContext::Env& blockingEnv, ConvertContext::Env& targetEnv);
    void mergeEnvs(const ir::ExprPtr& cond, const ConvertContext::Env& thenEnv,
                   const ConvertContext::Env& elseEnv, ConvertContext::Env& outEnv,
                   const ConvertContext::Env& thenFallbackEnv,
                   const ConvertContext::Env& elseFallbackEnv,
                   const ConvertContext::Env* initThenEnv = nullptr,
                   const ConvertContext::Env* initElseEnv = nullptr);
    void mergeReturnState(const ir::ExprPtr& cond, const ReturnState& thenRet,
                          const ReturnState& elseRet, ReturnState& outRet);

    ExprConverter& exprConverter_;
    AssertionConverter& assertionConverter_;
    uint32_t fnCallDepth_ = 0;
    std::unordered_set<ir::SignalId> heldSignals_;
};

} // namespace formalrnm::frontend
