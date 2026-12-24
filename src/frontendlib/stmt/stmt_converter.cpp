// SPDX-License-Identifier: MIT
#include "stmt_converter.hpp"

#include "assertion_converter.hpp"
#include "cond_specializer.hpp"
#include "const_eval.hpp"
#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/TimingControl.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/expressions/LiteralExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/statements/ConditionalStatements.h>
#include <slang/ast/statements/LoopStatements.h>
#include <slang/ast/statements/MiscStatements.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/Type.h>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

/// True for a delay of at most one step of the time precision. Nothing can happen before it ends.
bool isWithinFirstTimeStep(const ast::TimingControl& timing) {
    if (timing.kind == ast::TimingControlKind::OneStepDelay)
        return true;
    const auto* delay = timing.as_if<ast::DelayControl>();
    const auto* literal = delay ? delay->expr.as_if<ast::TimeLiteral>() : nullptr;
    if (!literal)
        return false;
    const auto scale = literal->getScale();
    const double step = scale.apply(static_cast<double>(scale.precision.magnitude),
                                    scale.precision.unit, /*roundToPrecision=*/true);
    return literal->getValue() <= step;
}

} // namespace

StmtConverter::StmtConverter(ConvertContext& ctx, ExprConverter& expr,
                             AssertionConverter& assertions)
    : AstConverterBase(ctx), expr_(expr), assertions_(assertions), merger_(ctx, process_),
      targets_(ctx, expr, process_), subroutines_(ctx, expr, *this, targets_, process_),
      loops_(ctx, expr, *this) {
    expr.setFunctionInliner(subroutines_);
}

void StmtConverter::convert(const ast::Statement& stmt, const ExecState& state,
                            const std::string& label) {
    const ConvertContext::PathScope pathScope(ctx_, state.pathCond);
    try {
        convertNode(stmt, state, label);
    } catch (const ConvertError& err) {
        ctx_.diag().rethrowWithLocation(err, stmt.sourceRange.start());
    }
}

void StmtConverter::convertNode(const ast::Statement& stmt, const ExecState& state,
                                const std::string& label) {
    switch (stmt.kind) {
        case ast::StatementKind::Empty: return;
        case ast::StatementKind::List:
            for (const auto* child : stmt.as<ast::StatementList>().list) {
                if (state.hasReturned())
                    break;
                if (child)
                    convertUnlessReturned(*child, state);
            }
            return;
        case ast::StatementKind::Block: {
            const auto& block = stmt.as<ast::BlockStatement>();
            // Parallel processes have no fixed order, and those of `join_none` start only when
            // the parent process waits.
            if (block.blockKind != ast::StatementBlockKind::Sequential)
                throw ConvertError("fork blocks are not supported" +
                                   ctx_.diag().at(stmt.sourceRange.start()));
            const bool isNamed = block.blockSymbol && !block.blockSymbol->name.empty();
            convert(block.body, state, isNamed ? std::string(block.blockSymbol->name) : label);
            return;
        }
        case ast::StatementKind::VariableDeclaration:
            convertVarDecl(stmt.as<ast::VariableDeclStatement>(), state);
            return;
        case ast::StatementKind::ExpressionStatement:
            convertExpression(stmt.as<ast::ExpressionStatement>().expr, state);
            return;
        case ast::StatementKind::Conditional:
            convertConditional(stmt.as<ast::ConditionalStatement>(), state);
            return;
        case ast::StatementKind::Case: convertCase(stmt.as<ast::CaseStatement>(), state); return;
        case ast::StatementKind::ForLoop:
            loops_.convertFor(stmt.as<ast::ForLoopStatement>(), state);
            return;
        case ast::StatementKind::ForeachLoop:
            loops_.convertForeach(stmt.as<ast::ForeachLoopStatement>(), state);
            return;
        case ast::StatementKind::RepeatLoop:
            loops_.convertRepeat(stmt.as<ast::RepeatLoopStatement>(), state);
            return;
        case ast::StatementKind::Return:
            convertReturn(stmt.as<ast::ReturnStatement>(), state);
            return;
        case ast::StatementKind::ImmediateAssertion:
            assertions_.convertImmediate(stmt.as<ast::ImmediateAssertionStatement>(),
                                         state.blocking, state.pathCond, label);
            return;
        case ast::StatementKind::ConcurrentAssertion:
            if (process_.region == Region::Initial)
                throw ConvertError("concurrent assertions in initial blocks are not supported");
            assertions_.convertConcurrent(stmt.as<ast::ConcurrentAssertionStatement>(),
                                          state.pathCond, label, state.isSequential);
            return;
        case ast::StatementKind::Timed: convertTimed(stmt.as<ast::TimedStatement>(), state); return;
        default: throw ConvertError("unsupported statement kind in FormalRNM subset");
    }
}

void StmtConverter::convertTimed(const ast::TimedStatement& timed, const ExecState& state) {
    // `initial begin #1ps; assert (x); end` checks x after everything at time 0 has settled.
    if (process_.region != Region::Initial || !isWithinFirstTimeStep(timed.timing)) {
        throw ConvertError(
            "intra-procedural timing/delay control (#delay / @event) is not supported" +
            ctx_.diag().at(timed.sourceRange.start()));
    }
    process_.afterDelay = true;
    convert(timed.stmt, state);
}

void StmtConverter::convertUnlessReturned(const ast::Statement& stmt, const ExecState& state) {
    const auto known = state.ret ? state.ret->returned->constBool() : false;
    if (known) {
        if (!*known)
            convert(stmt, state);
        return;
    }

    // A prior branch or iteration may have returned under a symbolic guard.
    const ReturnState before = *state.ret;
    const Env blockingBefore = state.blocking;
    const Env nbaBefore = state.nba;
    Branch child(state, ir::mkNot(before.returned));
    child.ret.returned = ir::mkFalse();
    convert(stmt, child.state);

    merger_.mergeEnvs(before.returned, blockingBefore, child.blocking, state.blocking,
                      blockingBefore, blockingBefore);
    if (state.isSequential) {
        merger_.mergeEnvs(before.returned, nbaBefore, child.nba, state.nba, blockingBefore,
                          child.blocking);
    }
    state.ret->merge(before.returned, before, child.ret);
    state.ret->returned = ir::mkOr(before.returned, child.ret.returned);
}

void StmtConverter::convertVarDecl(const ast::VariableDeclStatement& decl, const ExecState& state) {
    const auto& var = decl.symbol;
    const auto leaves = TypeConverter::flattenLeaves(var.getType());
    if (leaves.empty())
        throw ConvertError("unsupported local variable type: " + std::string(var.name));
    const bool isStatic = var.lifetime == ast::VariableLifetime::Static;
    if (isStatic && process_.region == Region::Clocked) {
        declarePersistent(var);
        return;
    }
    const auto* init = var.getInitializer();
    if (!init || (isStatic && process_.region != Region::Initial)) {
        const bool keepsValue = isStatic && process_.region != Region::Initial;
        subroutines_.bindUnassigned(var, var.getType(), keepsValue, state.blocking);
        return;
    }
    const auto values = expr_.convertAggregate(*init, state.blocking);
    if (values.size() != leaves.size())
        throw ConvertError("initializer shape mismatch for local variable: " +
                           std::string(var.name));
    for (size_t i = 0; i < leaves.size(); ++i) {
        state.blocking[EnvKey{&var, leaves[i].suffix}] =
            TypeConverter::coerceSort(values[i].second, leaves[i].sort);
    }
}

void StmtConverter::declarePersistent(const ast::VariableSymbol& var) {
    const auto leaves = TypeConverter::flattenLeaves(var.getType());
    if (ctx_.findSignal(EnvKey{&var, leaves[0].suffix}))
        return; // initialized once, before simulation starts
    LeafValueList values;
    if (const auto* init = var.getInitializer())
        values = expr_.convertAggregate(*init, {});
    for (size_t i = 0; i < leaves.size(); ++i) {
        const auto id = ctx_.registerPersistentLocal(var, leaves[i].suffix, leaves[i].sort);
        if (!values.empty()) {
            ctx_.drivers().bindExplicitInit(id, values.at(i).second, /*fromVarDecl=*/true);
        } else if (!leaves[i].fourState) {
            ctx_.drivers().bindExplicitInit(id, TypeConverter::defaultZero(leaves[i].sort),
                                            /*fromVarDecl=*/true);
        }
    }
}

void StmtConverter::convertExpression(const ast::Expression& expr, const ExecState& state) {
    const ScopedValue<const Env*> pending(process_.pendingNba,
                                          state.isSequential ? &state.nba : nullptr);
    switch (expr.kind) {
        case ast::ExpressionKind::Assignment:
            convertAssignment(expr.as<ast::AssignmentExpression>(), state);
            return;
        case ast::ExpressionKind::UnaryOp:
            convertIncrement(expr.as<ast::UnaryExpression>(), state);
            return;
        case ast::ExpressionKind::Call:
            subroutines_.convertCallStatement(expr.as<ast::CallExpression>(), state);
            return;
        default: throw ConvertError("unsupported non-assignment expression statement");
    }
}

void StmtConverter::convertAssignment(const ast::AssignmentExpression& assign,
                                      const ExecState& state) {
    if (const auto* timing = assign.timingControl) {
        if (timing->kind != ast::TimingControlKind::Delay &&
            timing->kind != ast::TimingControlKind::Delay3)
            throw ConvertError("intra-assignment event control is not supported");
        ctx_.diag().warnOnce("intra-assignment delay" +
                             ctx_.diag().at(assign.sourceRange.start()) +
                             " is ignored (zero-delay cycle model)");
    }
    if (assign.isNonBlocking() && !state.isSequential) {
        throw ConvertError(
            "non-blocking assignment (<=) is only supported inside clocked sequential blocks");
    }
    Env& target = assign.isNonBlocking() ? state.nba : state.blocking;
    const auto& lhs = assign.left();

    if (assign.isCompound()) {
        // slang embeds the compound operator and an LValueReferenceExpression inside right().
        const ConvertContext::LValueScope lvScope(ctx_, expr_.convert(lhs, state.blocking));
        targets_.write(lhs, expr_.convert(assign.right(), state.blocking), state.blocking, target);
    } else if (TypeConverter::isAggregate(*lhs.type)) {
        targets_.writeAggregate(lhs, expr_.convertAggregate(assign.right(), state.blocking),
                                state.blocking, target);
    } else {
        targets_.write(lhs, expr_.convert(assign.right(), state.blocking), state.blocking, target);
    }
}

void StmtConverter::convertIncrement(const ast::UnaryExpression& expr, const ExecState& state) {
    using UO = ast::UnaryOperator;
    const bool increments = expr.op == UO::Preincrement || expr.op == UO::Postincrement;
    if (!increments && expr.op != UO::Predecrement && expr.op != UO::Postdecrement)
        throw ConvertError("unsupported non-assignment expression statement");
    const ir::ExprPtr cur = expr_.convert(expr.operand(), state.blocking);
    if (!cur->sort.isBV())
        throw ConvertError("increment/decrement requires a bit-vector operand");
    const ir::ExprPtr one = ir::mkBV(1, cur->sort.width, cur->sort.isSigned);
    const ir::ExprPtr next =
        ir::mkExpr(increments ? ir::Op::Add : ir::Op::Sub, cur->sort, {cur, one});
    targets_.write(expr.operand(), next, state.blocking, state.blocking);
}

void StmtConverter::convertConditional(const ast::ConditionalStatement& stmt,
                                       const ExecState& state) {
    ir::ExprPtr cond = ir::mkTrue();
    for (const auto& c : stmt.conditions) {
        if (c.pattern)
            throw ConvertError("pattern matching in if-conditions is not supported");
        cond = ir::mkAnd(cond, TypeConverter::toBool(expr_.convert(*c.expr, state.blocking)));
    }

    // Short-circuit compile-time constant conditions (enables `if (i > 0) ch[i-1]` in unrolled
    // loops and bounded recursive functions with constant base cases).
    if (auto cv = evalConstInt(cond)) {
        if (const auto* taken = *cv != 0 ? &stmt.ifTrue : stmt.ifFalse)
            convert(*taken, state);
        return;
    }

    Branch thenBranch(state, cond);
    specializeUnderCond(ts(), thenBranch.blocking, cond, /*assumedVal=*/true);
    const Env thenInitial = thenBranch.blocking;
    convert(stmt.ifTrue, thenBranch.state);

    Branch elseBranch(state, ir::mkNot(cond));
    specializeUnderCond(ts(), elseBranch.blocking, cond, /*assumedVal=*/false);
    const Env elseInitial = elseBranch.blocking;
    if (stmt.ifFalse)
        convert(*stmt.ifFalse, elseBranch.state);

    merger_.merge(cond, thenBranch, elseBranch, state, {&thenInitial, &elseInitial});
}

void StmtConverter::convertCase(const ast::CaseStatement& stmt, const ExecState& state) {
    WildcardMode mode = WildcardMode::None;
    switch (stmt.condition) {
        case ast::CaseStatementCondition::Normal: break;
        case ast::CaseStatementCondition::WildcardJustZ: mode = WildcardMode::ZOnly; break;
        case ast::CaseStatementCondition::WildcardXOrZ:
        case ast::CaseStatementCondition::Inside: mode = WildcardMode::XAndZ; break;
    }
    const ir::ExprPtr value = expr_.convert(stmt.expr, state.blocking);
    std::vector<CaseBranch> branches;
    for (const auto& group : stmt.items) {
        ir::ExprPtr match = ir::mkFalse();
        for (const auto* item : group.expressions)
            match = ir::mkOr(match, expr_.matchItem(value, *item, mode, state.blocking));
        branches.push_back({match, group.stmt});
    }
    const ast::Statement* otherwise = stmt.defaultCase;
    if (!otherwise && !branches.empty() && coversAllValues(stmt, value, mode, state.blocking)) {
        otherwise = branches.back().stmt;
        branches.pop_back();
    }
    convertCaseBranches(branches, 0, otherwise, state);
}

bool StmtConverter::coversAllValues(const ast::CaseStatement& stmt, const ir::ExprPtr& value,
                                    WildcardMode mode, const Env& env) {
    // The selector is extended to the width of the widest item; `case (sel) 0: ... 3: ...`
    // compares 32 bits, of which only those of `sel` vary.
    std::vector<ir::ExprPtr> extensions;
    ir::ExprPtr selector = value;
    while (selector->op == ir::Op::ZExt || selector->op == ir::Op::SExt) {
        extensions.push_back(selector);
        selector = selector->args[0];
    }
    if (!selector->sort.isBV() || selector->sort.width > kMaxFullCaseBits)
        return false;
    const auto matchesAnItem = [&](const ir::ExprPtr& candidate) {
        for (const auto& group : stmt.items) {
            for (const auto* item : group.expressions) {
                const auto match = evalConstInt(expr_.matchItem(candidate, *item, mode, env));
                if (match && *match != 0)
                    return true;
            }
        }
        return false;
    };
    for (uint64_t v = 0; v < uint64_t{1} << selector->sort.width; ++v) {
        ir::ExprPtr candidate = ir::mkBV(v, selector->sort.width, selector->sort.isSigned);
        for (size_t i = extensions.size(); i-- > 0;)
            candidate = ir::mkExpr(extensions[i]->op, extensions[i]->sort, {candidate});
        if (!matchesAnItem(candidate))
            return false;
    }
    return true;
}

void StmtConverter::convertCaseBranches(const std::vector<CaseBranch>& branches, size_t idx,
                                        const ast::Statement* defaultCase, const ExecState& state) {
    if (idx >= branches.size()) {
        if (defaultCase)
            convert(*defaultCase, state);
        return;
    }
    const auto& [cond, stmt] = branches[idx];
    if (auto cv = evalConstInt(cond)) {
        if (*cv != 0)
            convert(*stmt, state);
        else
            convertCaseBranches(branches, idx + 1, defaultCase, state);
        return;
    }
    Branch thenBranch(state, cond);
    convert(*stmt, thenBranch.state);
    Branch elseBranch(state, ir::mkNot(cond));
    convertCaseBranches(branches, idx + 1, defaultCase, elseBranch.state);
    merger_.merge(cond, thenBranch, elseBranch, state);
}

void StmtConverter::convertReturn(const ast::ReturnStatement& stmt, const ExecState& state) {
    if (!state.ret)
        throw ConvertError("return statement outside user-defined function");
    auto& ret = *state.ret;
    if (stmt.expr) {
        const auto values = expr_.convertAggregate(*stmt.expr, state.blocking);
        if (values.size() != ret.value.size())
            throw ConvertError("return value shape mismatch");
        for (size_t i = 0; i < ret.value.size(); ++i) {
            ir::ExprPtr& slot = ret.value[i].second;
            slot = ir::mkIte(ret.returned, slot,
                             TypeConverter::coerceSort(values[i].second, slot->sort));
        }
    }
    ret.returned = ir::mkTrue();
}

} // namespace formalrnm::frontend
