// SPDX-License-Identifier: MIT
#include "reset_matcher.hpp"

#include <slang/ast/Expression.h>
#include <slang/ast/Statement.h>
#include <slang/ast/expressions/ConversionExpression.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/statements/ConditionalStatements.h>
#include <slang/ast/statements/MiscStatements.h>

#include <optional>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

const ast::Expression& skipConversions(const ast::Expression& expr) {
    const ast::Expression* e = &expr;
    while (const auto* conv = e->as_if<ast::ConversionExpression>())
        e = &conv->operand();
    return *e;
}

} // namespace

const ast::Statement* ResetMatcher::findBranch(const ast::Statement& body, ir::SignalId reset,
                                               bool activeLow) const {
    const ast::Statement* cur = &body;
    while (cur) {
        if (cur->kind == ast::StatementKind::Block) {
            cur = &cur->as<ast::BlockStatement>().body;
        } else if (cur->kind == ast::StatementKind::List) {
            const auto& list = cur->as<ast::StatementList>().list;
            if (list.size() == 1)
                cur = list[0];
            else
                break;
        } else {
            break;
        }
    }
    if (!cur || cur->kind != ast::StatementKind::Conditional)
        return nullptr;
    const auto& cond = cur->as<ast::ConditionalStatement>();
    const bool isReset =
        cond.conditions.size() == 1 && matches(*cond.conditions[0].expr, reset, activeLow);
    return isReset ? &cond.ifTrue : nullptr;
}

bool ResetMatcher::refersTo(const ast::Expression& expr, ir::SignalId reset) const {
    const auto* var = skipConversions(expr).as_if<ast::ValueExpressionBase>();
    const auto id = var ? ctx_.findSignal(&var->symbol) : std::nullopt;
    return id && ctx_.resolveWireAlias(*id) == reset;
}

bool ResetMatcher::matches(const ast::Expression& cond, ir::SignalId reset, bool activeLow) const {
    const ast::Expression* inner = &cond;
    bool negated = false;
    while (const auto* unary = inner->as_if<ast::UnaryExpression>()) {
        if (unary->op != ast::UnaryOperator::LogicalNot &&
            unary->op != ast::UnaryOperator::BitwiseNot)
            break;
        negated = !negated;
        inner = &unary->operand();
    }
    inner = &skipConversions(*inner);
    if (const auto* cmp = inner->as_if<ast::BinaryExpression>())
        return matchesComparison(*cmp, reset, activeLow, negated);
    return refersTo(*inner, reset) && negated == activeLow;
}

bool ResetMatcher::matchesComparison(const ast::BinaryExpression& cmp, ir::SignalId reset,
                                     bool activeLow, bool inverted) const {
    using BO = ast::BinaryOperator;
    const bool isNe = cmp.op == BO::Inequality || cmp.op == BO::CaseInequality;
    if (!isNe && cmp.op != BO::Equality && cmp.op != BO::CaseEquality)
        return false;
    for (const bool signalIsLeft : {true, false}) {
        if (!refersTo(signalIsLeft ? cmp.left() : cmp.right(), reset))
            continue;
        const auto value = ctx_.evalConstInt(signalIsLeft ? cmp.right() : cmp.left());
        if (value == 0 || value == 1)
            return ((*value == 0) ^ isNe ^ inverted) == activeLow; // tests for 0, as activeLow does
    }
    return false;
}

} // namespace formalrnm::frontend
