// SPDX-License-Identifier: MIT
#include "assertion_converter.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssertionExpr.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/statements/MiscStatements.h>

#include <utility>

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

/// The body of a named sequence or property, if `ae` is nothing but an instance of one. slang has
/// already substituted the arguments.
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

/// The repetition applied to `ae`, if any, and the sequence it repeats (null if `ae` itself is a
/// boolean expression).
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

bool AssertionConverter::isSequence(const ast::AssertionExpr& ae) {
    const auto& inner = unwrapSequenceParens(ae);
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

void AssertionConverter::flattenSequence(const ast::AssertionExpr& ae, uint32_t dMin,
                                         uint32_t dMax, std::vector<SequenceStep>& out) {
    const auto& inner = unwrapSequenceParens(ae);
    if (inner.kind == ast::AssertionExprKind::SequenceConcat) {
        bool first = true;
        for (const auto& elem : inner.as<ast::SequenceConcatExpr>().elements) {
            const auto [lo, hi] = boundedDelay(elem.delay);
            // The delay before the whole sequence adds to the one before its first element.
            flattenSequence(*elem.sequence, lo + (first ? dMin : 0), hi + (first ? dMax : 0), out);
            first = false;
        }
        return;
    }
    const auto [rep, body] = repetitionOf(inner);
    if (rep) {
        // A consequent holds as soon as one match exists, so if a ranged repetition is the last
        // step, its shortest form decides. `convertSequenceConsequent` checks "last".
        const auto [lo, hi] = boundedRepetition(*rep);
        if (lo != hi)
            throw ConvertError("ranged repetition in a consequent is not supported (a final "
                               "'[*m:n]' is equivalent to '[*m]')");
        for (uint32_t i = 0; i < lo; ++i) {
            const uint32_t d0 = i == 0 ? dMin : 1;
            const uint32_t d1 = i == 0 ? dMax : 1;
            if (body)
                flattenSequence(*body, d0, d1, out);
            else
                out.push_back({d0, d1, &inner});
        }
        return;
    }
    out.push_back({dMin, dMax, &inner});
}

ir::ExprPtr AssertionConverter::matchEnd(const ast::AssertionExpr& ae, const ir::ExprPtr& start,
                                         const ir::ExprPtr& disableCond) {
    const auto& inner = unwrapSequenceParens(ae);
    if (inner.kind == ast::AssertionExprKind::SequenceConcat) {
        ir::ExprPtr cur = start;
        for (const auto& elem : inner.as<ast::SequenceConcatExpr>().elements) {
            const auto [lo, hi] = boundedDelay(elem.delay);
            cur = matchEnd(*elem.sequence, delaySignal(cur, lo, hi, disableCond), disableCond);
        }
        return cur;
    }
    if (inner.kind == ast::AssertionExprKind::Binary && isSequence(inner)) {
        const auto& bin = inner.as<ast::BinaryAssertionExpr>(); // `or`
        return ir::mkOr(matchEnd(bin.left, start, disableCond),
                        matchEnd(bin.right, start, disableCond));
    }

    // Booleans that use $past etc. match only once enough history exists.
    auto convertBool = [&]() {
        ConvertContext::PastReqs past;
        ir::ExprPtr b = convertAssertionBool(inner, past);
        return past.empty() ? b : ir::mkAnd(getOrCreateHasPast(past), b);
    };
    const auto [rep, body] = repetitionOf(inner);
    if (!rep)
        return ir::mkAnd(start, convertBool());

    const auto [lo, hi] = boundedRepetition(*rep);
    const ir::ExprPtr once = body ? nullptr : convertBool();
    ir::ExprPtr cur = start;
    ir::ExprPtr any = ir::mkFalse();
    for (uint32_t i = 1; i <= hi; ++i) {
        if (i > 1)
            cur = delaySignal(cur, 1, 1, disableCond);
        cur = body ? matchEnd(*body, cur, disableCond) : ir::mkAnd(cur, once);
        if (i >= lo)
            any = ir::mkOr(any, cur);
    }
    return any;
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
    if (isSequence(inner))
        return matchEnd(inner, initialSeed ? initialSeed : ir::mkTrue(), disableCond);

    ir::ExprPtr res = convertAssertionBool(inner, pastReqs);
    if (initialSeed)
        return ir::mkAnd(initialSeed, res);
    return res;
}

void AssertionConverter::convertSequenceConsequent(const std::vector<SequenceStep>& steps,
                                                   const ir::ExprPtr& baseTrig,
                                                   const ir::ExprPtr& disableCond,
                                                   ir::Property& prop, bool recordAntecedent) {
    const ir::ExprPtr notDisabled = ir::mkNot(disableCond);
    for (size_t i = 0; i + 1 < steps.size(); ++i) {
        if (steps[i].dMin != steps[i].dMax) {
            throw ConvertError("a ranged delay in a consequent is supported only before the last "
                               "step of the sequence");
        }
    }

    // A single step with a fixed delay is a plain implication.
    if (steps.size() == 1 && steps[0].dMin == steps[0].dMax) {
        ir::ExprPtr trig = delaySignal(baseTrig, steps[0].dMin, steps[0].dMax, disableCond);
        ConvertContext::PastReqs past;
        ir::ExprPtr cond = convertAssertionBool(*steps[0].expr, past);
        prop.enable = ir::mkAnd(notDisabled, trig);
        if (!past.empty())
            prop.enable = ir::mkAnd(prop.enable, getOrCreateHasPast(past));
        prop.cond = cond;
        ctx_.addProperty(std::move(prop));
        return;
    }

    // Every step with a fixed delay must hold when its turn comes.
    ir::ExprPtr trig = baseTrig;
    ir::ExprPtr allOk = ir::mkTrue();
    for (const auto& step : steps) {
        ConvertContext::PastReqs past;
        ir::ExprPtr b = convertAssertionBool(*step.expr, past);
        if (step.dMin == step.dMax) {
            trig = delaySignal(trig, step.dMin, step.dMax, disableCond);
            ir::ExprPtr active =
                past.empty() ? trig : ir::mkAnd(trig, getOrCreateHasPast(past));
            allOk = ir::mkAnd(allOk, ir::mkImplies(active, b));
            continue;
        }
        // The last step may wait: an overlapping-safe shift register of pending obligations for
        // `##[dMin:dMax] b`, which fails when one is still unmet after dMax cycles.
        if (!past.empty())
            b = ir::mkAnd(getOrCreateHasPast(past), b);
        ir::ExprPtr cur = step.dMin == 0 ? ir::mkAnd(trig, ir::mkNot(b)) : trig;
        for (uint32_t k = 1; k <= step.dMax; ++k) {
            auto monId = ctx_.synthesizeMonitor("win", ir::Sort::boolean(), ir::mkFalse(),
                                                ir::mkAnd(notDisabled, cur));
            cur = (k >= step.dMin) ? ir::mkAnd(ts().ref(monId), ir::mkNot(b)) : ts().ref(monId);
        }
        allOk = ir::mkAnd(allOk, ir::mkNot(cur));
    }
    prop.enable = notDisabled;
    if (recordAntecedent)
        prop.antecedent = baseTrig;
    prop.cond = allOk;
    ctx_.addProperty(std::move(prop));
}

void AssertionConverter::convertImplication(const ast::BinaryAssertionExpr& bin,
                                            const ir::ExprPtr& pathCond,
                                            const ir::ExprPtr& disableCond, ir::Property& prop) {
    ir::ExprPtr notDisabled = ir::mkNot(disableCond);
    const bool isNonOverlapped = bin.op == ast::BinaryAssertionOperator::NonOverlappedImplication;

    // Both operands of `implies` start in the same cycle, while the consequent of `|->` starts
    // where the antecedent ends. The two agree only if the antecedent takes no time.
    if (bin.op == ast::BinaryAssertionOperator::Implies && isSequence(bin.left)) {
        throw ConvertError("'implies' with a sequence as its left operand is not supported (use "
                           "'|->' to check the right operand where the sequence ends)");
    }

    ConvertContext::PastReqs antPast;
    ir::ExprPtr ant = convertSequenceMatch(bin.left, disableCond, antPast,
                                           pathCond->constBool() == true ? nullptr : pathCond);
    ir::ExprPtr antGuard = !antPast.empty()
                               ? ir::mkAnd(notDisabled, getOrCreateHasPast(antPast))
                               : notDisabled;
    ir::ExprPtr rawTrig = ir::mkAnd(antGuard, ant);
    ir::ExprPtr baseTrig = isNonOverlapped ? delaySignal(rawTrig, 1, 1, disableCond) : rawTrig;

    const ast::AssertionExpr& rhs = unwrapSequenceParens(bin.right);
    if (isSequence(rhs)) {
        if (prop.kind == ir::Property::Kind::Cover) {
            ConvertContext::PastReqs consPast;
            ir::ExprPtr matchExpr = convertSequenceMatch(rhs, disableCond, consPast, baseTrig);
            prop.enable = notDisabled;
            prop.cond = matchExpr;
            ctx_.addProperty(std::move(prop));
            return;
        }
        std::vector<SequenceStep> steps;
        flattenSequence(rhs, 0, 0, steps);
        convertSequenceConsequent(steps, baseTrig, disableCond, prop, /*recordAntecedent=*/true);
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
                                           const ir::ExprPtr& pathCond, const std::string& label) {
    // The property itself is evaluated in every cycle, not just when procedural code reaches it.
    ConvertContext::PathScope pathScope(ctx_, ir::mkTrue());
    try {
        convertSpec(ca, pathCond, label);
    } catch (const ConvertError& err) {
        ctx_.rethrowWithLocation(err, ca.sourceRange.start());
    }
}

void AssertionConverter::convertSpec(const ast::ConcurrentAssertionStatement& ca,
                                     const ir::ExprPtr& pathCond, const std::string& label) {
    ir::Property::Kind propKind = mapAssertionKind(ca.assertionKind);

    ConvertContext::RegionScope region(ctx_, /*isProperty=*/true,
                                       ctx_.locString(ca.sourceRange.start()));
    const ast::AssertionExpr* spec = &ca.propertySpec;
    ir::ExprPtr disableCond = ir::mkFalse();
    ConvertContext::Env emptyEnv;

    // Unwrap Clocking / DisableIff / StrongWeak wrappers (validating clocking events), also those
    // inside named properties.
    bool hasDisable = false;
    while (spec) {
        if (spec->kind == ast::AssertionExprKind::Clocking) {
            const auto& clkExpr = spec->as<ast::ClockingAssertionExpr>();
            ctx_.recordSingleClockEvent(clkExpr.clocking);
            spec = &clkExpr.expr;
        } else if (spec->kind == ast::AssertionExprKind::DisableIff) {
            const auto& dis = spec->as<ast::DisableIffAssertionExpr>();
            disableCond = ir::mkOr(
                disableCond, TypeConverter::toBool(exprConverter_.convert(dis.condition, emptyEnv)));
            hasDisable = true;
            spec = &dis.expr;
        } else if (spec->kind == ast::AssertionExprKind::StrongWeak) {
            spec = &spec->as<ast::StrongWeakAssertionExpr>().expr;
        } else if (const auto* body = instanceBody(*spec)) {
            spec = body;
        } else {
            break;
        }
    }
    // `default disable iff` applies unless the property has its own (IEEE 1800 §16.15).
    if (const auto* def = hasDisable ? nullptr : ctx_.defaultDisable())
        disableCond = TypeConverter::toBool(exprConverter_.convert(*def, emptyEnv));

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
            convertImplication(bin, pathCond, disableCond, prop);
            return;
        }
    }

    // Standalone sequence property: for Assert/Assume, treat `seq` as `1'b1 |-> seq`;
    // for Cover, match any cycle where `seq` finishes matching.
    const bool always = pathCond->constBool() == true;
    if (prop.kind != ir::Property::Kind::Cover && isSequence(*spec)) {
        std::vector<SequenceStep> steps;
        flattenSequence(*spec, 0, 0, steps);
        convertSequenceConsequent(steps, ir::mkAnd(notDisabled, pathCond), disableCond, prop,
                                  /*recordAntecedent=*/!always);
        return;
    }

    ConvertContext::PastReqs pastReqs;
    if (prop.kind == ir::Property::Kind::Cover) {
        prop.cond = convertSequenceMatch(*spec, disableCond, pastReqs, always ? nullptr : pathCond);
    } else {
        prop.cond = ir::mkImplies(pathCond, convertSequenceMatch(*spec, disableCond, pastReqs));
        if (!always)
            prop.antecedent = pathCond;
    }
    prop.enable = !pastReqs.empty()
                      ? ir::mkAnd(notDisabled, getOrCreateHasPast(pastReqs))
                      : notDisabled;
    ctx_.addProperty(std::move(prop));
}

ir::ExprPtr AssertionConverter::convertAssertionBool(const ast::AssertionExpr& ae,
                                                     ConvertContext::PastReqs& pastReqs) {
    ConvertContext::Env emptyEnv;
    if (const auto* body = instanceBody(ae))
        return convertAssertionBool(*body, pastReqs);
    switch (ae.kind) {
        case ast::AssertionExprKind::Simple: {
            const auto& simp = ae.as<ast::SimpleAssertionExpr>();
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
            if (swm.repetition || !swm.matchItems.empty())
                throw ConvertError("a repeated sequence is not supported in this position");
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
