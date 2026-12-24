// SPDX-License-Identifier: MIT
//
// Statement symbolic conversion: slang::ast::Statement -> SSA Env / IR updates.
#pragma once

#include "ast_converter_base.hpp"
#include "branch_merger.hpp"
#include "exec_state.hpp"
#include "item_matcher.hpp"
#include "loop_unroller.hpp"
#include "subroutine_converter.hpp"
#include "target_writer.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace slang::ast {
class AssignmentExpression;
class CaseStatement;
class ConditionalStatement;
class Expression;
class ReturnStatement;
class Statement;
class UnaryExpression;
class TimedStatement;
class VariableDeclStatement;
class VariableSymbol;
} // namespace slang::ast

namespace formalrnm::frontend {

class AssertionConverter;
class ExprConverter;

/// Executes statements symbolically, and delegates larger topics to the classes it consists of.
class StmtConverter final : public AstConverterBase {
public:
    StmtConverter(ConvertContext& ctx, ExprConverter& expr, AssertionConverter& assertions);

    /// Executes `stmt` from `state`. `label` names assertions that have no name of their own.
    void convert(const slang::ast::Statement& stmt, const ExecState& state,
                 const std::string& label = {});
    /// Like `convert`, but has no effect on paths on which the subroutine has returned already.
    void convertUnlessReturned(const slang::ast::Statement& stmt, const ExecState& state);
    /// An assignment, increment, or call used as a statement.
    void convertExpression(const slang::ast::Expression& expr, const ExecState& state);

    SubroutineConverter& subroutines() { return subroutines_; }

    /// Declares which kind of code is converted while the result lives.
    ScopedValue<Region> enterRegion(Region region) { return {process_.region, region}; }
    /// Starts an `initial` block at time 0; its delays are forgotten when the result is destroyed.
    ScopedValue<bool> startTime() { return {process_.afterDelay, false}; }
    void clearHeldSignals() { process_.heldSignals.clear(); }
    /// True if `id` kept its previous value on some path since the last `clearHeldSignals`.
    bool wasHeld(ir::SignalId id) const { return process_.heldSignals.contains(id); }

private:
    /// A `case` with a selector of at most this many bits is checked for listing all values.
    static constexpr uint32_t kMaxFullCaseBits = 10;

    struct CaseBranch {
        ir::ExprPtr cond;
        const slang::ast::Statement* stmt = nullptr;
    };

    void convertNode(const slang::ast::Statement& stmt, const ExecState& state,
                     const std::string& label);
    void convertVarDecl(const slang::ast::VariableDeclStatement& decl, const ExecState& state);
    void declarePersistent(const slang::ast::VariableSymbol& var);
    void convertAssignment(const slang::ast::AssignmentExpression& assign, const ExecState& state);
    void convertIncrement(const slang::ast::UnaryExpression& expr, const ExecState& state);
    void convertTimed(const slang::ast::TimedStatement& timed, const ExecState& state);
    void convertConditional(const slang::ast::ConditionalStatement& stmt, const ExecState& state);
    void convertCase(const slang::ast::CaseStatement& stmt, const ExecState& state);
    /// True if the items match every value of `value`, so that the last one needs no condition.
    bool coversAllValues(const slang::ast::CaseStatement& stmt, const ir::ExprPtr& value,
                         WildcardMode mode, const Env& env);
    void convertCaseBranches(const std::vector<CaseBranch>& branches, size_t idx,
                             const slang::ast::Statement* defaultCase, const ExecState& state);
    void convertReturn(const slang::ast::ReturnStatement& stmt, const ExecState& state);

    ExprConverter& expr_;
    AssertionConverter& assertions_;
    ProcessState process_;
    BranchMerger merger_;
    TargetWriter targets_;
    SubroutineConverter subroutines_;
    LoopUnroller loops_;
};

} // namespace formalrnm::frontend
