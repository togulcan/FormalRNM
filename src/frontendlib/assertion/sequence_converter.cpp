// SPDX-License-Identifier: MIT
#include "sequence_converter.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "sva_syntax.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssertionExpr.h>

namespace formalrnm::frontend {

namespace ast = slang::ast;

const ast::AssertionExpr& SequenceConverter::unwrap(const ast::AssertionExpr& ae) {
    const ast::AssertionExpr* cur = &ae;
    while (cur) {
        if (cur->kind == ast::AssertionExprKind::Clocking) {
            const auto& clkExpr = cur->as<ast::ClockingAssertionExpr>();
            ctx_.clocks().recordClockingEvent(clkExpr.clocking);
            cur = &clkExpr.expr;
        } else if (cur->kind == ast::AssertionExprKind::StrongWeak) {
            cur = &cur->as<ast::StrongWeakAssertionExpr>().expr;
        } else if (cur->kind == ast::AssertionExprKind::SequenceWithMatch) {
            const auto& swm = cur->as<ast::SequenceWithMatchExpr>();
            if (!swm.matchItems.empty())
                throw ConvertError("SVA sequence match items are not supported");
            if (swm.repetition)
                break;
            cur = &swm.expr;
        } else if (const auto* body = instanceBody(*cur)) {
            cur = body;
        } else {
            break;
        }
    }
    return *cur;
}

bool SequenceConverter::isSequence(const ast::AssertionExpr& ae) {
    const auto& inner = unwrap(ae);
    switch (inner.kind) {
        case ast::AssertionExprKind::SequenceConcat: return true;
        case ast::AssertionExprKind::SequenceWithMatch: return true; // repeated
        case ast::AssertionExprKind::Simple:
            return inner.as<ast::SimpleAssertionExpr>().repetition.has_value();
        case ast::AssertionExprKind::Binary: {
            const auto& bin = inner.as<ast::BinaryAssertionExpr>();
            return bin.op == ast::BinaryAssertionOperator::Or &&
                   (isSequence(bin.left) || isSequence(bin.right));
        }
        default: return false;
    }
}

std::vector<SequenceStep> SequenceConverter::flatten(const ast::AssertionExpr& ae) {
    std::vector<SequenceStep> steps;
    flattenInto(ae, 0, 0, steps);
    return steps;
}

void SequenceConverter::flattenInto(const ast::AssertionExpr& ae, uint32_t dMin, uint32_t dMax,
                                    std::vector<SequenceStep>& out) {
    const auto& inner = unwrap(ae);
    if (inner.kind == ast::AssertionExprKind::SequenceConcat) {
        bool first = true;
        for (const auto& elem : inner.as<ast::SequenceConcatExpr>().elements) {
            const auto [lo, hi] = boundedDelay(elem.delay);
            // The delay before the whole sequence adds to the one before its first element.
            flattenInto(*elem.sequence, lo + (first ? dMin : 0), hi + (first ? dMax : 0), out);
            first = false;
        }
        return;
    }
    const auto [rep, body] = repetitionOf(inner);
    if (rep) {
        // A consequent holds as soon as one match exists, so if a ranged repetition is the last
        // step, its shortest form decides. `AssertionConverter` checks "last".
        const auto [lo, hi] = boundedRepetition(*rep);
        if (lo != hi)
            throw ConvertError("ranged repetition in a consequent is not supported (a final "
                               "'[*m:n]' is equivalent to '[*m]')");
        for (uint32_t i = 0; i < lo; ++i) {
            const uint32_t d0 = i == 0 ? dMin : 1;
            const uint32_t d1 = i == 0 ? dMax : 1;
            if (body)
                flattenInto(*body, d0, d1, out);
            else
                out.push_back({d0, d1, &inner});
        }
        return;
    }
    out.push_back({dMin, dMax, &inner});
}

ir::ExprPtr SequenceConverter::match(const ast::AssertionExpr& ae, const ir::ExprPtr& start,
                                     const ir::ExprPtr& disableCond, PastReqs& pastReqs) {
    const auto& inner = unwrap(ae);
    return isSequence(inner) ? matchEnd(inner, start, disableCond)
                             : ir::mkAnd(start, convertBool(inner, pastReqs));
}

ir::ExprPtr SequenceConverter::matchEnd(const ast::AssertionExpr& ae, const ir::ExprPtr& start,
                                        const ir::ExprPtr& disableCond) {
    const auto& inner = unwrap(ae);
    if (inner.kind == ast::AssertionExprKind::SequenceConcat) {
        ir::ExprPtr cur = start;
        for (const auto& elem : inner.as<ast::SequenceConcatExpr>().elements) {
            const auto [lo, hi] = boundedDelay(elem.delay);
            cur = matchEnd(*elem.sequence, monitors_.delay(cur, lo, hi, disableCond), disableCond);
        }
        return cur;
    }
    if (inner.kind == ast::AssertionExprKind::Binary && isSequence(inner)) {
        const auto& bin = inner.as<ast::BinaryAssertionExpr>(); // `or`
        return ir::mkOr(matchEnd(bin.left, start, disableCond),
                        matchEnd(bin.right, start, disableCond));
    }
    if (repetitionOf(inner).first)
        return matchRepeated(inner, start, disableCond);
    PastReqs past;
    const ir::ExprPtr cond = convertBool(inner, past);
    return ir::mkAnd(start, past.empty() ? cond : ir::mkAnd(monitors_.hasPast(past), cond));
}

ir::ExprPtr SequenceConverter::matchRepeated(const ast::AssertionExpr& ae, const ir::ExprPtr& start,
                                             const ir::ExprPtr& disableCond) {
    const auto [rep, body] = repetitionOf(ae);
    const auto [lo, hi] = boundedRepetition(*rep);
    ir::ExprPtr once;
    if (!body) {
        // Booleans that use $past etc. match only once enough history exists.
        PastReqs past;
        once = convertStep(ae, past);
        if (!past.empty())
            once = ir::mkAnd(monitors_.hasPast(past), once);
    }
    ir::ExprPtr cur = start;
    ir::ExprPtr any = ir::mkFalse();
    for (uint32_t i = 1; i <= hi; ++i) {
        if (i > 1)
            cur = monitors_.delay(cur, 1, 1, disableCond);
        cur = body ? matchEnd(*body, cur, disableCond) : ir::mkAnd(cur, once);
        if (i >= lo)
            any = ir::mkOr(any, cur);
    }
    return any;
}

ir::ExprPtr SequenceConverter::convertStep(const ast::AssertionExpr& ae, PastReqs& pastReqs) {
    const auto* simple = ae.as_if<ast::SimpleAssertionExpr>();
    if (!simple || instanceBody(ae))
        return convertBool(ae, pastReqs);
    const ConvertContext::PastScope scope(ctx_);
    ir::ExprPtr res = TypeConverter::toBool(expr_.convert(simple->expr, {}));
    pastReqs.merge(scope.pastReqs());
    return res;
}

ir::ExprPtr SequenceConverter::convertBool(const ast::AssertionExpr& ae, PastReqs& pastReqs) {
    if (const auto* body = instanceBody(ae))
        return convertBool(*body, pastReqs);
    switch (ae.kind) {
        case ast::AssertionExprKind::Simple:
            // Ignoring the repetition would check `a[*3] and b` as `a and b`.
            if (ae.as<ast::SimpleAssertionExpr>().repetition)
                throw ConvertError("a repeated sequence is not supported in this position");
            return convertStep(ae, pastReqs);
        case ast::AssertionExprKind::Clocking: {
            const auto& clkExpr = ae.as<ast::ClockingAssertionExpr>();
            ctx_.clocks().recordClockingEvent(clkExpr.clocking);
            return convertBool(clkExpr.expr, pastReqs);
        }
        case ast::AssertionExprKind::StrongWeak:
            return convertBool(ae.as<ast::StrongWeakAssertionExpr>().expr, pastReqs);
        case ast::AssertionExprKind::SequenceWithMatch: {
            const auto& swm = ae.as<ast::SequenceWithMatchExpr>();
            if (swm.repetition || !swm.matchItems.empty())
                throw ConvertError("a repeated sequence is not supported in this position");
            return convertBool(swm.expr, pastReqs);
        }
        case ast::AssertionExprKind::Unary: {
            const auto& u = ae.as<ast::UnaryAssertionExpr>();
            if (u.op == ast::UnaryAssertionOperator::Not)
                return ir::mkNot(convertBool(u.expr, pastReqs));
            throw ConvertError("unsupported unary SVA operator");
        }
        case ast::AssertionExprKind::Binary:
            return convertBinary(ae.as<ast::BinaryAssertionExpr>(), pastReqs);
        default:
            throw ConvertError("unsupported SVA assertion expression kind");
    }
}

ir::ExprPtr SequenceConverter::convertBinary(const ast::BinaryAssertionExpr& ae,
                                             PastReqs& pastReqs) {
    const ir::ExprPtr l = convertBool(ae.left, pastReqs);
    const ir::ExprPtr r = convertBool(ae.right, pastReqs);
    switch (ae.op) {
        case ast::BinaryAssertionOperator::And: return ir::mkAnd(l, r);
        case ast::BinaryAssertionOperator::Or: return ir::mkOr(l, r);
        case ast::BinaryAssertionOperator::Implies:
        case ast::BinaryAssertionOperator::OverlappedImplication: return ir::mkImplies(l, r);
        case ast::BinaryAssertionOperator::Iff:
            return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {l, r});
        default: throw ConvertError("unsupported binary SVA operator");
    }
}

} // namespace formalrnm::frontend
