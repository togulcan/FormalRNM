// SPDX-License-Identifier: MIT
#include "assertion_converter.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssertionExpr.h>
#include <slang/ast/statements/MiscStatements.h>

#include <optional>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

constexpr uint32_t kMaxSequenceDelay = 64;

std::optional<ir::Property::Kind> mapAssertionKind(ast::AssertionKind kind) {
    switch (kind) {
        case ast::AssertionKind::Assert: return ir::Property::Kind::Assert;
        case ast::AssertionKind::Assume: return ir::Property::Kind::Assume;
        case ast::AssertionKind::CoverProperty:
        case ast::AssertionKind::CoverSequence: return ir::Property::Kind::Cover;
        case ast::AssertionKind::Restrict:
        case ast::AssertionKind::Expect: return std::nullopt;
    }
    return std::nullopt;
}

} // namespace

AssertionConverter::AssertionConverter(ConvertContext& ctx, ExprConverter& exprConverter) :
    AstConverterBase(ctx), exprConverter_(exprConverter) {}

const ast::AssertionExpr& AssertionConverter::unwrapSequenceParens(const ast::AssertionExpr& ae) {
    const ast::AssertionExpr* cur = &ae;
    while (cur) {
        if (cur->kind == ast::AssertionExprKind::Clocking) {
            cur = &cur->as<ast::ClockingAssertionExpr>().expr;
        } else if (cur->kind == ast::AssertionExprKind::StrongWeak) {
            cur = &cur->as<ast::StrongWeakAssertionExpr>().expr;
        } else if (cur->kind == ast::AssertionExprKind::SequenceWithMatch) {
            const auto& swm = cur->as<ast::SequenceWithMatchExpr>();
            if (swm.repetition.has_value() || !swm.matchItems.empty())
                throw ConvertError("SVA sequence repetitions and match items are not supported");
            cur = &swm.expr;
        } else {
            break;
        }
    }
    return *cur;
}

ir::ExprPtr AssertionConverter::getOrCreateHasPast(const ir::ExprPtr& disableCond) {
    // Per-property valid-previous-cycle monitor: init = 0, next = !disableCond.
    auto id = ctx_.synthesizeMonitor("has_past", ir::Sort::boolean(), ir::mkFalse(),
                                     ir::mkNot(disableCond));
    return ts().ref(id);
}

ir::ExprPtr AssertionConverter::delaySignal(const ir::ExprPtr& sig, uint32_t dMin, uint32_t dMax,
                                            const ir::ExprPtr& disableCond) {
    if (dMax > kMaxSequenceDelay)
        throw ConvertError("SVA sequence delay exceeds maximum supported bound (64)");
    if (dMin > dMax)
        throw ConvertError("invalid SVA sequence delay range");
    if (dMax == 0)
        return sig;

    ir::ExprPtr notDisabled = ir::mkNot(disableCond);
    ir::ExprPtr prev = sig;
    ir::ExprPtr result = (dMin == 0) ? sig : ir::mkFalse();
    for (uint32_t k = 1; k <= dMax; ++k) {
        auto monId = ctx_.synthesizeMonitor("seq", ir::Sort::boolean(), ir::mkFalse(),
                                            ir::mkAnd(notDisabled, prev));
        prev = ts().ref(monId);
        if (k >= dMin)
            result = ir::mkOr(result, prev);
    }
    return result;
}

ir::ExprPtr AssertionConverter::convertSequenceMatch(const ast::AssertionExpr& ae,
                                                     const ir::ExprPtr& disableCond, bool& usedPast,
                                                     const ir::ExprPtr& initialSeed) {
    const ast::AssertionExpr& inner = unwrapSequenceParens(ae);
    if (inner.kind == ast::AssertionExprKind::SequenceConcat) {
        const auto& concat = inner.as<ast::SequenceConcatExpr>();
        ir::ExprPtr cur = initialSeed;
        for (size_t i = 0; i < concat.elements.size(); ++i) {
            const auto& elem = concat.elements[i];
            if (!elem.delay.max.has_value())
                throw ConvertError("unbounded SVA sequence delay ($) is not supported");
            uint32_t dMin = elem.delay.min;
            uint32_t dMax = *elem.delay.max;

            // Each element that uses $past/$rose/$fell/$stable/$changed is self-guarded on cycle 0
            // here so callers do not synthesize redundant outer has_past monitors.
            bool elemUsedPast = false;
            ir::ExprPtr elemExpr = convertSequenceMatch(*elem.sequence, disableCond, elemUsedPast);
            if (elemUsedPast)
                elemExpr = ir::mkAnd(getOrCreateHasPast(disableCond), elemExpr);

            if (i == 0 && !cur) {
                if (dMax == 0)
                    cur = elemExpr;
                else
                    cur = ir::mkAnd(delaySignal(ir::mkTrue(), dMin, dMax, disableCond), elemExpr);
            } else {
                cur = ir::mkAnd(delaySignal(cur, dMin, dMax, disableCond), elemExpr);
            }
        }
        return cur ? cur : ir::mkTrue();
    }

    ir::ExprPtr res = convertAssertionBool(inner, usedPast);
    if (initialSeed)
        return ir::mkAnd(initialSeed, res);
    return res;
}

void AssertionConverter::convertSequenceConsequent(const ast::SequenceConcatExpr& concat,
                                                   const ir::ExprPtr& baseTrig,
                                                   const ir::ExprPtr& disableCond,
                                                   ir::Property& prop, bool recordAntecedent) {
    ir::ExprPtr notDisabled = ir::mkNot(disableCond);

    bool allFixed = true;
    for (const auto& elem : concat.elements) {
        if (!elem.delay.max.has_value())
            throw ConvertError("unbounded SVA sequence delay ($) is not supported");
        if (*elem.delay.max > kMaxSequenceDelay)
            throw ConvertError("SVA sequence delay exceeds maximum supported bound (64)");
        if (elem.delay.min != *elem.delay.max)
            allFixed = false;
    }

    if (allFixed) {
        ir::ExprPtr trig = baseTrig;
        if (concat.elements.size() == 1) {
            const auto& elem = concat.elements[0];
            trig = delaySignal(trig, elem.delay.min, elem.delay.min, disableCond);
            bool consUsedPast = false;
            ir::ExprPtr elemExpr = convertAssertionBool(*elem.sequence, consUsedPast);
            prop.enable = ir::mkAnd(notDisabled, trig);
            if (consUsedPast)
                prop.enable = ir::mkAnd(prop.enable, getOrCreateHasPast(disableCond));
            prop.cond = elemExpr;
            ctx_.addProperty(std::move(prop));
            return;
        }

        ir::ExprPtr allOk = ir::mkTrue();
        for (const auto& elem : concat.elements) {
            trig = delaySignal(trig, elem.delay.min, elem.delay.min, disableCond);
            bool consUsedPast = false;
            ir::ExprPtr elemExpr = convertAssertionBool(*elem.sequence, consUsedPast);
            ir::ExprPtr stepTrig =
                consUsedPast ? ir::mkAnd(trig, getOrCreateHasPast(disableCond)) : trig;
            allOk = ir::mkAnd(allOk, ir::mkImplies(stepTrig, elemExpr));
        }
        prop.enable = notDisabled;
        if (recordAntecedent)
            prop.antecedent = baseTrig;
        prop.cond = allOk;
        ctx_.addProperty(std::move(prop));
        return;
    }

    if (concat.elements.size() == 1) {
        const auto& elem = concat.elements[0];
        uint32_t dMin = elem.delay.min;
        uint32_t dMax = *elem.delay.max;
        bool consUsedPast = false;
        ir::ExprPtr b = convertAssertionBool(*elem.sequence, consUsedPast);
        if (consUsedPast)
            b = ir::mkAnd(getOrCreateHasPast(disableCond), b);

        // Overlapping-safe pending-obligation shift register for `##[dMin:dMax] b`.
        ir::ExprPtr cur = (dMin == 0) ? ir::mkAnd(baseTrig, ir::mkNot(b)) : baseTrig;
        for (uint32_t k = 1; k <= dMax; ++k) {
            auto monId = ctx_.synthesizeMonitor("win", ir::Sort::boolean(), ir::mkFalse(),
                                                ir::mkAnd(notDisabled, cur));
            cur = (k >= dMin) ? ir::mkAnd(ts().ref(monId), ir::mkNot(b)) : ts().ref(monId);
        }
        prop.enable = notDisabled;
        if (recordAntecedent)
            prop.antecedent = baseTrig;
        prop.cond = ir::mkNot(cur);
        ctx_.addProperty(std::move(prop));
        return;
    }

    throw ConvertError(
        "multi-step ranged sequence delays in assertion/assumption consequent are not supported "
        "yet");
}

void AssertionConverter::convertImplication(const ast::BinaryAssertionExpr& bin,
                                            const ir::ExprPtr& disableCond, ir::Property& prop) {
    ir::ExprPtr notDisabled = ir::mkNot(disableCond);
    const bool isNonOverlapped = bin.op == ast::BinaryAssertionOperator::NonOverlappedImplication;

    bool antUsedPast = false;
    ir::ExprPtr ant = convertSequenceMatch(bin.left, disableCond, antUsedPast);
    ir::ExprPtr antGuard =
        antUsedPast ? ir::mkAnd(notDisabled, getOrCreateHasPast(disableCond)) : notDisabled;
    ir::ExprPtr rawTrig = ir::mkAnd(antGuard, ant);
    ir::ExprPtr baseTrig = isNonOverlapped ? delaySignal(rawTrig, 1, 1, disableCond) : rawTrig;

    const ast::AssertionExpr& rhs = unwrapSequenceParens(bin.right);
    if (rhs.kind == ast::AssertionExprKind::SequenceConcat) {
        if (prop.kind == ir::Property::Kind::Cover) {
            bool consUsedPast = false;
            ir::ExprPtr matchExpr = convertSequenceMatch(rhs, disableCond, consUsedPast, baseTrig);
            prop.enable = notDisabled;
            prop.cond = matchExpr;
            ctx_.addProperty(std::move(prop));
            return;
        }
        convertSequenceConsequent(rhs.as<ast::SequenceConcatExpr>(), baseTrig, disableCond, prop,
                                  /*recordAntecedent=*/true);
        return;
    }

    bool consUsedPast = false;
    ir::ExprPtr cons = convertAssertionBool(bin.right, consUsedPast);
    if (isNonOverlapped) {
        prop.enable = ir::mkAnd(notDisabled, baseTrig);
        if (consUsedPast)
            prop.enable = ir::mkAnd(prop.enable, getOrCreateHasPast(disableCond));
        prop.cond = cons;
    } else {
        prop.antecedent = ant;
        prop.cond = ir::mkImplies(ant, cons);
        prop.enable = (antUsedPast || consUsedPast)
                          ? ir::mkAnd(notDisabled, getOrCreateHasPast(disableCond))
                          : notDisabled;
    }
    ctx_.addProperty(std::move(prop));
}

void AssertionConverter::convertImmediate(const ast::ImmediateAssertionStatement& ia,
                                          const ConvertContext::Env& env,
                                          const ir::ExprPtr& pathCond, const std::string& label) {
    auto propKind = mapAssertionKind(ia.assertionKind);
    if (!propKind)
        return; // ignore restrict/expect

    ir::Property prop;
    prop.kind = *propKind;
    prop.name = ctx_.nextPropertyName(prop.kind, /*concurrent=*/false, label);
    prop.cond = TypeConverter::toBool(exprConverter_.convert(ia.cond, env));
    prop.enable = pathCond;
    prop.location = ctx_.locString(ia.sourceRange.start());
    prop.concurrent = false;
    ctx_.addProperty(std::move(prop));
}

void AssertionConverter::convertConcurrent(const ast::ConcurrentAssertionStatement& ca,
                                           const std::string& label) {
    auto propKind = mapAssertionKind(ca.assertionKind);
    if (!propKind)
        return; // ignore restrict/expect

    const ast::AssertionExpr* spec = &ca.propertySpec;
    ir::ExprPtr disableCond = ir::mkFalse();
    ConvertContext::Env emptyEnv;

    // Unwrap Clocking / DisableIff / StrongWeak wrappers.
    while (spec) {
        if (spec->kind == ast::AssertionExprKind::Clocking) {
            spec = &spec->as<ast::ClockingAssertionExpr>().expr;
        } else if (spec->kind == ast::AssertionExprKind::DisableIff) {
            const auto& dis = spec->as<ast::DisableIffAssertionExpr>();
            disableCond = ir::mkOr(
                disableCond, TypeConverter::toBool(exprConverter_.convert(dis.condition, emptyEnv)));
            spec = &dis.expr;
        } else if (spec->kind == ast::AssertionExprKind::StrongWeak) {
            spec = &spec->as<ast::StrongWeakAssertionExpr>().expr;
        } else {
            break;
        }
    }

    ir::Property prop;
    prop.kind = *propKind;
    prop.name = ctx_.nextPropertyName(prop.kind, /*concurrent=*/true, label);
    prop.location = ctx_.locString(ca.sourceRange.start());
    prop.concurrent = true;

    ir::ExprPtr notDisabled = ir::mkNot(disableCond);

    // Top-level implication (`|->`, `|=>`, `->`).
    if (spec->kind == ast::AssertionExprKind::Binary) {
        const auto& bin = spec->as<ast::BinaryAssertionExpr>();
        if (bin.op == ast::BinaryAssertionOperator::NonOverlappedImplication ||
            bin.op == ast::BinaryAssertionOperator::OverlappedImplication ||
            bin.op == ast::BinaryAssertionOperator::Implies) {
            convertImplication(bin, disableCond, prop);
            return;
        }
    }

    // Standalone sequence property: for Assert/Assume, treat `seq` as `1'b1 |-> seq`;
    // for Cover, match any cycle where `seq` finishes matching.
    const ast::AssertionExpr& unwrapped = unwrapSequenceParens(*spec);
    if (unwrapped.kind == ast::AssertionExprKind::SequenceConcat &&
        prop.kind != ir::Property::Kind::Cover) {
        convertSequenceConsequent(unwrapped.as<ast::SequenceConcatExpr>(), notDisabled, disableCond,
                                  prop, /*recordAntecedent=*/false);
        return;
    }

    bool usedPast = false;
    ir::ExprPtr cond = convertSequenceMatch(*spec, disableCond, usedPast);
    prop.enable = usedPast ? ir::mkAnd(notDisabled, getOrCreateHasPast(disableCond)) : notDisabled;
    prop.cond = cond;
    ctx_.addProperty(std::move(prop));
}

ir::ExprPtr AssertionConverter::convertAssertionBool(const ast::AssertionExpr& ae, bool& usedPast) {
    ConvertContext::Env emptyEnv;
    switch (ae.kind) {
        case ast::AssertionExprKind::Simple: {
            const auto& simp = ae.as<ast::SimpleAssertionExpr>();
            if (simp.repetition)
                throw ConvertError("SVA sequence repetitions are not supported in Phase 1");
            ConvertContext::PastScope scope(ctx_);
            ir::ExprPtr res = TypeConverter::toBool(exprConverter_.convert(simp.expr, emptyEnv));
            if (scope.usedPast())
                usedPast = true;
            return res;
        }
        case ast::AssertionExprKind::Clocking:
            return convertAssertionBool(ae.as<ast::ClockingAssertionExpr>().expr, usedPast);
        case ast::AssertionExprKind::StrongWeak:
            return convertAssertionBool(ae.as<ast::StrongWeakAssertionExpr>().expr, usedPast);
        case ast::AssertionExprKind::SequenceWithMatch: {
            const auto& swm = ae.as<ast::SequenceWithMatchExpr>();
            if (swm.repetition.has_value() || !swm.matchItems.empty())
                throw ConvertError("SVA sequence repetitions and match items are not supported");
            return convertAssertionBool(swm.expr, usedPast);
        }
        case ast::AssertionExprKind::Unary: {
            const auto& u = ae.as<ast::UnaryAssertionExpr>();
            if (u.op == ast::UnaryAssertionOperator::Not)
                return ir::mkNot(convertAssertionBool(u.expr, usedPast));
            throw ConvertError("unsupported unary SVA operator");
        }
        case ast::AssertionExprKind::Binary: {
            const auto& b = ae.as<ast::BinaryAssertionExpr>();
            ir::ExprPtr l = convertAssertionBool(b.left, usedPast);
            ir::ExprPtr r = convertAssertionBool(b.right, usedPast);
            switch (b.op) {
                case ast::BinaryAssertionOperator::And: return ir::mkAnd(l, r);
                case ast::BinaryAssertionOperator::Or: return ir::mkOr(l, r);
                case ast::BinaryAssertionOperator::Implies:
                case ast::BinaryAssertionOperator::OverlappedImplication:
                    return ir::mkImplies(l, r);
                case ast::BinaryAssertionOperator::Iff:
                    return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {l, r});
                default:
                    throw ConvertError("unsupported binary SVA operator");
            }
        }
        default:
            throw ConvertError("unsupported SVA assertion expression kind");
    }
}

} // namespace formalrnm::frontend
