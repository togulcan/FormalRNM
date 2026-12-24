// SPDX-License-Identifier: MIT
#include "sva_syntax.hpp"

#include "convert.hpp"

#include <slang/ast/expressions/AssertionExpr.h>
#include <slang/ast/expressions/MiscExpressions.h>

#include <string>

namespace formalrnm::frontend {

namespace ast = slang::ast;

const ast::AssertionExpr* instanceBody(const ast::AssertionExpr& ae) {
    const auto* simple = ae.as_if<ast::SimpleAssertionExpr>();
    if (!simple || simple->repetition ||
        simple->expr.kind != ast::ExpressionKind::AssertionInstance)
        return nullptr;
    const auto& inst = simple->expr.as<ast::AssertionInstanceExpression>();
    if (inst.isRecursiveProperty)
        throw ConvertError("recursive property '" + std::string(inst.symbol.name) +
                           "' is not supported");
    if (!inst.localVars.empty())
        throw ConvertError("local variables in '" + std::string(inst.symbol.name) +
                           "' are not supported");
    return &inst.body;
}

std::pair<const ast::SequenceRepetition*, const ast::AssertionExpr*> repetitionOf(
    const ast::AssertionExpr& ae) {
    if (const auto* swm = ae.as_if<ast::SequenceWithMatchExpr>())
        return {swm->repetition ? &*swm->repetition : nullptr, &swm->expr};
    const auto* simple = ae.as_if<ast::SimpleAssertionExpr>();
    if (!simple || !simple->repetition)
        return {nullptr, nullptr};
    const ast::AssertionExpr* body = nullptr;
    if (simple->expr.kind == ast::ExpressionKind::AssertionInstance)
        body = &simple->expr.as<ast::AssertionInstanceExpression>().body;
    return {&*simple->repetition, body};
}

std::pair<uint32_t, uint32_t> boundedDelay(const ast::SequenceRange& range) {
    if (!range.max.has_value())
        throw ConvertError("unbounded SVA sequence delay ($) is not supported");
    if (*range.max > kMaxSequenceDelay)
        throw ConvertError("SVA sequence delay exceeds maximum supported bound (64)");
    return {range.min, *range.max};
}

std::pair<uint32_t, uint32_t> boundedRepetition(const ast::SequenceRepetition& rep) {
    if (rep.kind != ast::SequenceRepetition::Consecutive)
        throw ConvertError("non-consecutive SVA repetitions ([->n], [=n]) are not supported");
    if (!rep.range.max.has_value())
        throw ConvertError("unbounded SVA repetitions ([*], [+], [*n:$]) are not supported");
    if (rep.range.min == 0)
        throw ConvertError("SVA repetitions that may be empty ([*0]) are not supported");
    if (*rep.range.max > kMaxSequenceDelay)
        throw ConvertError("SVA repetition exceeds maximum supported bound (64)");
    return {rep.range.min, *rep.range.max};
}

} // namespace formalrnm::frontend
