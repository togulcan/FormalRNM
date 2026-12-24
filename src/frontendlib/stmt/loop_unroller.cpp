// SPDX-License-Identifier: MIT
#include "loop_unroller.hpp"

#include "const_eval.hpp"
#include "convert.hpp"
#include "expr_converter.hpp"
#include "stmt_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/statements/LoopStatements.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/Type.h>

#include <optional>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

/// Replaces a value that is constant by a literal, so that expressions do not grow per iteration.
ir::ExprPtr foldConstant(const ir::ExprPtr& e) {
    const auto value = e->sort.isBV() ? evalConstInt(e) : std::nullopt;
    return value ? ir::mkBV(static_cast<uint64_t>(*value), e->sort.width, e->sort.isSigned) : e;
}

/// The variable that a loop step such as `i += 2` or `i++` assigns, if any.
const ast::Expression* stepTarget(const ast::Expression& step) {
    if (const auto* assign = step.as_if<ast::AssignmentExpression>())
        return &assign->left();
    if (const auto* unary = step.as_if<ast::UnaryExpression>())
        return &unary->operand();
    return nullptr;
}

} // namespace

void LoopUnroller::checkIterations(uint64_t count, const std::string& what) const {
    const uint32_t limit = ctx_.options().maxLoopIterations;
    if (count > limit) {
        throw ConvertError(what + " exceeded maximum static unroll limit (" +
                           std::to_string(limit) +
                           " iterations; configurable via max_loop_iterations)");
    }
}

void LoopUnroller::bindLoopVars(const ast::ForLoopStatement& loop, const ExecState& state) {
    for (const auto* var : loop.loopVars) {
        if (!var)
            continue;
        const auto sort = TypeConverter::typeToSort(var->getType());
        if (!sort)
            throw ConvertError("unsupported for-loop variable type: " + std::string(var->name));
        const auto* init = var->getInitializer();
        const ir::ExprPtr value =
            init ? TypeConverter::coerceSort(expr_.convert(*init, state.blocking), *sort)
                 : TypeConverter::defaultZero(*sort);
        state.blocking[EnvKey{var, {}}] = foldConstant(value);
    }
}

void LoopUnroller::convertStep(const ast::Expression& step, const ExecState& state) {
    stmt_.convertExpression(step, state);
    const auto* target = stepTarget(step);
    if (!target)
        return;
    const auto path = expr_.paths().tryResolve(*target, state.blocking);
    if (!path || path->hasSlice)
        return;
    if (auto it = state.blocking.find(path->key()); it != state.blocking.end())
        it->second = foldConstant(it->second);
}

void LoopUnroller::convertFor(const ast::ForLoopStatement& loop, const ExecState& state) {
    bindLoopVars(loop, state);
    for (const auto* init : loop.initializers) {
        if (init)
            convertStep(*init, state);
    }

    for (uint64_t iteration = 1;; ++iteration) {
        if (loop.stopExpr) {
            const auto cond = evalConstInt(
                TypeConverter::toBool(expr_.convert(*loop.stopExpr, state.blocking)));
            if (!cond)
                throw ConvertError("for-loop condition must evaluate to a compile-time constant");
            if (*cond == 0)
                break;
        }
        checkIterations(iteration, "for-loop");
        stmt_.convertUnlessReturned(loop.body, state);
        if (state.hasReturned())
            break;
        for (const auto* step : loop.steps) {
            if (step)
                convertStep(*step, state);
        }
    }

    for (const auto* var : loop.loopVars) {
        if (var)
            state.blocking.erase(EnvKey{var, {}});
    }
    for (const auto* init : loop.initializers) {
        const auto* target = init ? stepTarget(*init) : nullptr;
        const auto* name = target ? target->as_if<ast::ValueExpressionBase>() : nullptr;
        if (name && ctx_.isLoopCounter(name->symbol))
            state.blocking.erase(EnvKey{&name->symbol, {}});
    }
}

void LoopUnroller::convertForeach(const ast::ForeachLoopStatement& loop, const ExecState& state) {
    convertForeachDim(loop, 0, state);
}

void LoopUnroller::convertForeachDim(const ast::ForeachLoopStatement& loop, size_t dimIdx,
                                     const ExecState& state) {
    if (dimIdx >= loop.loopDims.size()) {
        stmt_.convertUnlessReturned(loop.body, state);
        return;
    }

    const auto& dim = loop.loopDims[dimIdx];
    int32_t idx = 0;
    int32_t step = 1;
    uint32_t count = 0;
    if (dim.range.has_value()) {
        idx = dim.range->left;
        step = dim.range->isDescending() ? -1 : 1;
        count = dim.range->width();
    } else if (dimIdx == 0) {
        const auto* array = loop.arrayRef.as_if<ast::ValueExpressionBase>();
        if (!array)
            throw ConvertError("foreach over non-symbol dynamic array is not supported");
        const auto size = ctx_.findDynamicArraySize(&array->symbol);
        if (!size)
            throw ConvertError("foreach over dynamic array with unknown size");
        count = *size;
    } else {
        throw ConvertError("multi-dimensional dynamic foreach is not supported");
    }
    checkIterations(count, "foreach loop");

    for (uint32_t i = 0; i < count && !state.hasReturned(); ++i, idx += step) {
        if (dim.loopVar) {
            state.blocking[EnvKey{dim.loopVar, {}}] =
                ir::mkBV(static_cast<uint64_t>(int64_t{idx}), 32, /*isSigned=*/true);
        }
        convertForeachDim(loop, dimIdx + 1, state);
    }
    if (dim.loopVar)
        state.blocking.erase(EnvKey{dim.loopVar, {}});
}

void LoopUnroller::convertRepeat(const ast::RepeatLoopStatement& loop, const ExecState& state) {
    const auto count = expr_.evalConstInt(loop.count, state.blocking);
    if (!count)
        throw ConvertError("repeat-loop count must evaluate to a compile-time constant");
    if (*count <= 0)
        return;
    checkIterations(static_cast<uint64_t>(*count), "repeat-loop");
    for (int64_t i = 0; i < *count && !state.hasReturned(); ++i)
        stmt_.convertUnlessReturned(loop.body, state);
}

} // namespace formalrnm::frontend
