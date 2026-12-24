// SPDX-License-Identifier: MIT
// Statement symbolic conversion: slang::ast::Statement -> SSA Env / IR updates.
#pragma once

#include "ast_converter_base.hpp"
#include "expr_converter.hpp"
#include "ir.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace slang::ast {
class CallExpression;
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

    /// Inlines a function call in an expression. The body sees the caller's current values of
    /// module variables (`callerEnv`) but may not assign them.
    LeafValueList convertFunctionCall(const slang::ast::SubroutineSymbol& sub,
                                      const std::vector<LeafValueList>& argValues,
                                      const ConvertContext::Env& callerEnv);
    LeafValueList convertResolutionFunction(const slang::ast::SubroutineSymbol& resolver,
                                            const std::vector<LeafValueList>& driverValues);

    /// The kind of code being converted, which decides what an unassigned local variable holds.
    enum class Region : uint8_t {
        Combinational,
        Clocked, ///< Static locals keep their value from one execution to the next.
        Initial, ///< Executes once.
        Function,
    };
    class RegionGuard {
    public:
        RegionGuard(StmtConverter& conv, Region region) : conv_(conv), prev_(conv.region_) {
            conv_.region_ = region;
        }
        ~RegionGuard() { conv_.region_ = prev_; }

        RegionGuard(const RegionGuard&) = delete;
        RegionGuard& operator=(const RegionGuard&) = delete;

    private:
        StmtConverter& conv_;
        Region prev_;
    };

    /// Signals whose previous value was carried through some path of the converted statements
    /// (not assigned on all paths, or only partially assigned).
    void clearHeldSignals() { heldSignals_.clear(); }
    bool wasHeld(ir::SignalId id) const { return heldSignals_.contains(id); }

private:
    struct CaseBranch {
        ir::ExprPtr cond;
        const slang::ast::Statement* stmt = nullptr;
    };

    void convertStatement(const slang::ast::Statement& stmt, ConvertContext::Env& blockingEnv,
                          ConvertContext::Env& nbaEnv, const ir::ExprPtr& pathCond,
                          bool isSequential, const std::string& label, ReturnState* retState);
    /// A task or void function called as a statement: inlined in place, so it may assign
    /// module variables and output arguments.
    void convertCallStatement(const slang::ast::CallExpression& call,
                              ConvertContext::Env& blockingEnv, ConvertContext::Env& nbaEnv,
                              bool isSequential);
    /// Binds the value that a local variable has before its first assignment.
    void bindUnassigned(const slang::ast::Symbol& var, const slang::ast::Type& type, bool isStatic,
                        ConvertContext::Env& env);
    /// Rejects writes that cannot be represented: side effects of functions in expressions, and
    /// `=` to a variable that already has a pending `<=` in the same block.
    void checkWrite(const ConvertContext::EnvKey& key, const ConvertContext::Env& targetEnv) const;
    void writeDynamicTarget(const slang::ast::Expression& lhs, const LeafValueList& values,
                            ConvertContext::Env& blockingEnv, ConvertContext::Env& targetEnv);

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
    void writePart(const ExprConverter::TargetPart& part, ConvertContext::Env& blockingEnv,
                   ConvertContext::Env& targetEnv);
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
    Region region_ = Region::Combinational;
    const ConvertContext::Env* pendingNba_ = nullptr; ///< During blocking assignments.
    std::unordered_set<ir::SignalId> heldSignals_;
};

} // namespace formalrnm::frontend
