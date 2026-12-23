// SPDX-License-Identifier: MIT
#include "assertion_converter.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssertionExpr.h>
#include <slang/ast/statements/MiscStatements.h>

#include <algorithm>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

constexpr uint32_t kMaxSequenceDelay = 64;

ir::Property::Kind mapAssertionKind(ast::AssertionKind kind) {
    switch (kind) {
        case ast::AssertionKind::Assert: return ir::Property::Kind::Assert;
        case ast::AssertionKind::Assume:
        case ast::AssertionKind::Restrict: return ir::Property::Kind::Assume;
        case ast::AssertionKind::CoverProperty:
        case ast::AssertionKind::CoverSequence: return ir::Property::Kind::Cover;
        case ast::AssertionKind::Expect:
            throw ConvertError(
                "expect assertion statement is not supported in formal verification");
    }
    throw ConvertError("unsupported assertion kind");
}

} // namespace

AssertionConverter::AssertionConverter(ConvertContext& ctx, ExprConverter& exprConverter) :
    AstConverterBase(ctx), exprConverter_(exprConverter) {}

const ast::AssertionExpr& AssertionConverter::unwrapSequenceParens(const ast::AssertionExpr& ae) {
    const ast::AssertionExpr* cur = &ae;
    while (cur) {
        if (cur->kind == ast::AssertionExprKind::Clocking) {
            const auto& clkExpr = cur->as<ast::ClockingAssertionExpr>();
            ctx_.recordSingleClockEvent(clkExpr.clocking);
            cur = &clkExpr.expr;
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

ir::ExprPtr AssertionConverter::getOrCreateHasPast(const ConvertContext::PastReqs& reqs) {
    // Valid-history monitor chain: 0 until `ticks` clock ticks (or gated ticks, for
    // `$past(x, N, gating)`) have elapsed since time zero. Sampled-value functions keep
    // sampling while `disable iff` holds (IEEE 1800 §16.9.3, §16.12), so the guard must NOT
    // depend on the disable condition: the first cycle after reset release is checked.
    if (reqs.empty())
        return ir::mkTrue();

    ir::ExprPtr guard = ir::mkTrue();

    if (reqs.ticks > 0) {
        ir::ExprPtr cur = ir::mkTrue();
        for (uint32_t k = 0; k < reqs.ticks; ++k) {
            auto id = ctx_.synthesizeMonitor("has_past", ir::Sort::boolean(), ir::mkFalse(),
                                             cur);
            cur = ts().ref(id);
        }
        guard = ir::mkAnd(guard, cur);
    }

    for (const auto& g : reqs.gated) {
        if (g.ticks == 0)
            continue;
        ir::ExprPtr cur = ir::mkTrue();
        for (uint32_t k = 0; k < g.ticks; ++k) {
            auto id =
                ctx_.synthesizeMonitor("has_past_g", ir::Sort::boolean(), ir::mkFalse(), nullptr);
            ir::ExprPtr self = ts().ref(id);
            ts().signals[id].next = ir::mkIte(g.gate, cur, self);
            cur = self;
        }
        guard = ir::mkAnd(guard, cur);
    }
    return guard;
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
                                                     const ir::ExprPtr& disableCond,
                                                     ConvertContext::PastReqs& pastReqs,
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

            // Each element that uses $past/$rose/$fell/$stable/$changed is self-guarded for its
            // exact history depth here so callers do not synthesize redundant outer monitors.
            ConvertContext::PastReqs elemPast;
            ir::ExprPtr elemExpr = convertSequenceMatch(*elem.sequence, disableCond, elemPast);
            if (!elemPast.empty())
                elemExpr = ir::mkAnd(getOrCreateHasPast(elemPast), elemExpr);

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

    ir::ExprPtr res = convertAssertionBool(inner, pastReqs);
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
            ConvertContext::PastReqs consPast;
            ir::ExprPtr elemExpr = convertAssertionBool(*elem.sequence, consPast);
            prop.enable = ir::mkAnd(notDisabled, trig);
            if (!consPast.empty())
                prop.enable = ir::mkAnd(prop.enable, getOrCreateHasPast(consPast));
            prop.cond = elemExpr;
            ctx_.addProperty(std::move(prop));
            return;
        }

        ir::ExprPtr allOk = ir::mkTrue();
        for (const auto& elem : concat.elements) {
            trig = delaySignal(trig, elem.delay.min, elem.delay.min, disableCond);
            ConvertContext::PastReqs consPast;
            ir::ExprPtr elemExpr = convertAssertionBool(*elem.sequence, consPast);
            ir::ExprPtr stepTrig = !consPast.empty()
                                       ? ir::mkAnd(trig, getOrCreateHasPast(consPast))
                                       : trig;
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
        ConvertContext::PastReqs consPast;
        ir::ExprPtr b = convertAssertionBool(*elem.sequence, consPast);
        if (!consPast.empty())
            b = ir::mkAnd(getOrCreateHasPast(consPast), b);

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

    ConvertContext::PastReqs antPast;
    ir::ExprPtr ant = convertSequenceMatch(bin.left, disableCond, antPast);
    ir::ExprPtr antGuard = !antPast.empty()
                               ? ir::mkAnd(notDisabled, getOrCreateHasPast(antPast))
                               : notDisabled;
    ir::ExprPtr rawTrig = ir::mkAnd(antGuard, ant);
    ir::ExprPtr baseTrig = isNonOverlapped ? delaySignal(rawTrig, 1, 1, disableCond) : rawTrig;

    const ast::AssertionExpr& rhs = unwrapSequenceParens(bin.right);
    if (rhs.kind == ast::AssertionExprKind::SequenceConcat) {
        if (prop.kind == ir::Property::Kind::Cover) {
            ConvertContext::PastReqs consPast;
            ir::ExprPtr matchExpr = convertSequenceMatch(rhs, disableCond, consPast, baseTrig);
            prop.enable = notDisabled;
            prop.cond = matchExpr;
            ctx_.addProperty(std::move(prop));
            return;
        }
        convertSequenceConsequent(rhs.as<ast::SequenceConcatExpr>(), baseTrig, disableCond, prop,
                                  /*recordAntecedent=*/true);
        return;
    }

    ConvertContext::PastReqs consPast;
    ir::ExprPtr cons = convertAssertionBool(bin.right, consPast);
    if (isNonOverlapped) {
        prop.enable = ir::mkAnd(notDisabled, baseTrig);
        if (!consPast.empty())
            prop.enable = ir::mkAnd(prop.enable, getOrCreateHasPast(consPast));
        prop.cond = cons;
    } else {
        ConvertContext::PastReqs allPast = antPast;
        allPast.merge(consPast);
        prop.antecedent = ant;
        prop.cond = ir::mkImplies(ant, cons);
        prop.enable = !allPast.empty()
                          ? ir::mkAnd(notDisabled, getOrCreateHasPast(allPast))
                          : notDisabled;
    }
    ctx_.addProperty(std::move(prop));
}

void AssertionConverter::convertImmediate(const ast::ImmediateAssertionStatement& ia,
                                          const ConvertContext::Env& env,
                                          const ir::ExprPtr& pathCond, const std::string& label) {
    ir::Property prop;
    prop.kind = mapAssertionKind(ia.assertionKind);
    prop.name = ctx_.nextPropertyName(prop.kind, /*concurrent=*/false, label);
    prop.cond = TypeConverter::toBool(exprConverter_.convert(ia.cond, env));
    prop.enable = pathCond;
    prop.location = ctx_.locString(ia.sourceRange.start());
    prop.concurrent = false;
    ctx_.addProperty(std::move(prop));
}

void AssertionConverter::convertConcurrent(const ast::ConcurrentAssertionStatement& ca,
                                           const std::string& label) {
    ir::Property::Kind propKind = mapAssertionKind(ca.assertionKind);

    ConvertContext::RegionScope region(ctx_, /*isProperty=*/true,
                                       ctx_.locString(ca.sourceRange.start()));
    const ast::AssertionExpr* spec = &ca.propertySpec;
    ir::ExprPtr disableCond = ir::mkFalse();
    ConvertContext::Env emptyEnv;

    // Unwrap Clocking / DisableIff / StrongWeak wrappers (validating clocking events).
    while (spec) {
        if (spec->kind == ast::AssertionExprKind::Clocking) {
            const auto& clkExpr = spec->as<ast::ClockingAssertionExpr>();
            ctx_.recordSingleClockEvent(clkExpr.clocking);
            spec = &clkExpr.expr;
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

    ctx_.inheritRegionEvents();
    if (disableCond->constBool() != false)
        disableCond = ctx_.registerRegionDisable(disableCond);

    ir::Property prop;
    prop.kind = propKind;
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

    ConvertContext::PastReqs pastReqs;
    ir::ExprPtr cond = convertSequenceMatch(*spec, disableCond, pastReqs);
    prop.enable = !pastReqs.empty()
                      ? ir::mkAnd(notDisabled, getOrCreateHasPast(pastReqs))
                      : notDisabled;
    prop.cond = cond;
    ctx_.addProperty(std::move(prop));
}

ir::ExprPtr AssertionConverter::convertAssertionBool(const ast::AssertionExpr& ae,
                                                     ConvertContext::PastReqs& pastReqs) {
    ConvertContext::Env emptyEnv;
    switch (ae.kind) {
        case ast::AssertionExprKind::Simple: {
            const auto& simp = ae.as<ast::SimpleAssertionExpr>();
            if (simp.repetition)
                throw ConvertError("SVA sequence repetitions are not supported in Phase 1");
            ConvertContext::PastScope scope(ctx_);
            ir::ExprPtr res = TypeConverter::toBool(exprConverter_.convert(simp.expr, emptyEnv));
            pastReqs.merge(scope.pastReqs());
            return res;
        }
        case ast::AssertionExprKind::Clocking: {
            const auto& clkExpr = ae.as<ast::ClockingAssertionExpr>();
            ctx_.recordSingleClockEvent(clkExpr.clocking);
            return convertAssertionBool(clkExpr.expr, pastReqs);
        }
        case ast::AssertionExprKind::StrongWeak:
            return convertAssertionBool(ae.as<ast::StrongWeakAssertionExpr>().expr, pastReqs);
        case ast::AssertionExprKind::SequenceWithMatch: {
            const auto& swm = ae.as<ast::SequenceWithMatchExpr>();
            if (swm.repetition.has_value() || !swm.matchItems.empty())
                throw ConvertError("SVA sequence repetitions and match items are not supported");
            return convertAssertionBool(swm.expr, pastReqs);
        }
        case ast::AssertionExprKind::Unary: {
            const auto& u = ae.as<ast::UnaryAssertionExpr>();
            if (u.op == ast::UnaryAssertionOperator::Not)
                return ir::mkNot(convertAssertionBool(u.expr, pastReqs));
            throw ConvertError("unsupported unary SVA operator");
        }
        case ast::AssertionExprKind::Binary: {
            const auto& b = ae.as<ast::BinaryAssertionExpr>();
            ir::ExprPtr l = convertAssertionBool(b.left, pastReqs);
            ir::ExprPtr r = convertAssertionBool(b.right, pastReqs);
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
