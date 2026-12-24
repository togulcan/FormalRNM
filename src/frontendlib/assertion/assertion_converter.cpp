// SPDX-License-Identifier: MIT
#include "assertion_converter.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "sva_syntax.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssertionExpr.h>
#include <slang/ast/statements/MiscStatements.h>

#include <utility>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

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

AssertionConverter::AssertionConverter(ConvertContext& ctx, ExprConverter& expr)
    : AstConverterBase(ctx), expr_(expr), monitors_(ctx), sequences_(ctx, expr, monitors_) {}

void AssertionConverter::addProperty(Spec& s, ir::ExprPtr enable, ir::ExprPtr cond) {
    s.prop.enable = std::move(enable);
    s.prop.cond = std::move(cond);
    ctx_.addProperty(std::move(s.prop));
}

void AssertionConverter::convertImmediate(const ast::ImmediateAssertionStatement& ia,
                                          const Env& env, const ir::ExprPtr& pathCond,
                                          const std::string& label) {
    ir::Property prop;
    prop.kind = mapAssertionKind(ia.assertionKind);
    prop.name = ctx_.nextPropertyName(prop.kind, /*concurrent=*/false, label);
    prop.cond = TypeConverter::toBool(expr_.convert(ia.cond, env));
    prop.enable = pathCond;
    prop.location = ctx_.locString(ia.sourceRange.start());
    prop.concurrent = false;
    ctx_.addProperty(std::move(prop));
}

void AssertionConverter::convertConcurrent(const ast::ConcurrentAssertionStatement& ca,
                                           const ir::ExprPtr& pathCond, const std::string& label,
                                           bool isInClockedBlock) {
    // The property itself is evaluated in every cycle, not just when procedural code reaches it.
    const ConvertContext::PathScope pathScope(ctx_, ir::mkTrue());
    try {
        Spec s;
        s.prop.kind = mapAssertionKind(ca.assertionKind);
        s.prop.location = ctx_.locString(ca.sourceRange.start());
        s.prop.concurrent = true;
        s.pathCond = pathCond;

        const ClockTracker::RegionScope region(ctx_.clocks(), /*isProperty=*/true,
                                               s.prop.location);
        const auto& spec = convertHeader(ca.propertySpec, isInClockedBlock, s.disableCond);
        s.notDisabled = ir::mkNot(s.disableCond);
        s.prop.name = ctx_.nextPropertyName(s.prop.kind, /*concurrent=*/true, label);
        convertSpec(spec, s);
    } catch (const ConvertError& err) {
        ctx_.diag().rethrowWithLocation(err, ca.sourceRange.start());
    }
}

const ast::AssertionExpr& AssertionConverter::convertHeader(const ast::AssertionExpr& spec,
                                                            bool hasClock,
                                                            ir::ExprPtr& disableCond) {
    const ast::AssertionExpr* cur = &spec;
    disableCond = ir::mkFalse();
    bool hasDisable = false;
    while (true) {
        if (const auto* clocking = cur->as_if<ast::ClockingAssertionExpr>()) {
            ctx_.clocks().recordClockingEvent(clocking->clocking);
            hasClock = true;
            cur = &clocking->expr;
        } else if (const auto* disable = cur->as_if<ast::DisableIffAssertionExpr>()) {
            disableCond = ir::mkOr(
                disableCond, TypeConverter::toBool(expr_.convert(disable->condition, {})));
            hasDisable = true;
            cur = &disable->expr;
        } else if (const auto* strongWeak = cur->as_if<ast::StrongWeakAssertionExpr>()) {
            cur = &strongWeak->expr;
        } else if (const auto* body = instanceBody(*cur)) {
            cur = body;
        } else {
            break;
        }
    }
    // The clock of the surrounding block goes before `default clocking` (IEEE 1800 §16.16).
    if (const auto* clocking = hasClock ? nullptr : ctx_.defaultClocking())
        ctx_.clocks().recordClockingEvent(*clocking);
    // `default disable iff` applies unless the property has its own (IEEE 1800 §16.15).
    if (const auto* def = hasDisable ? nullptr : ctx_.defaultDisable())
        disableCond = TypeConverter::toBool(expr_.convert(*def, {}));

    ctx_.clocks().inheritRegionEvents();
    if (disableCond->constBool() != false)
        disableCond = ctx_.registerRegionDisable(disableCond);
    return *cur;
}

void AssertionConverter::convertSpec(const ast::AssertionExpr& spec, Spec& s) {
    if (const auto* bin = spec.as_if<ast::BinaryAssertionExpr>();
        bin && (bin->op == ast::BinaryAssertionOperator::NonOverlappedImplication ||
                bin->op == ast::BinaryAssertionOperator::OverlappedImplication ||
                bin->op == ast::BinaryAssertionOperator::Implies)) {
        convertImplication(*bin, s);
        return;
    }

    // A cover property is hit wherever the sequence finishes matching.
    PastReqs past;
    if (s.prop.kind == ir::Property::Kind::Cover) {
        ir::ExprPtr cond = sequences_.match(spec, s.pathCond, s.disableCond, past);
        addProperty(s, monitors_.whenHasPast(past, s.notDisabled), std::move(cond));
        return;
    }

    // An assertion or assumption requires that a match starts in every cycle: `1'b1 |-> seq`.
    const bool always = s.pathCond->constBool() == true;
    if (sequences_.isSequence(spec)) {
        convertConsequent(sequences_.flatten(spec), ir::mkAnd(s.notDisabled, s.pathCond), s,
                          /*recordAntecedent=*/!always);
        return;
    }
    ir::ExprPtr cond =
        ir::mkImplies(s.pathCond, sequences_.match(spec, ir::mkTrue(), s.disableCond, past));
    if (!always)
        s.prop.antecedent = s.pathCond;
    addProperty(s, monitors_.whenHasPast(past, s.notDisabled), std::move(cond));
}

void AssertionConverter::convertImplication(const ast::BinaryAssertionExpr& bin, Spec& s) {
    // Both operands of `implies` start in the same cycle, while the consequent of `|->` starts
    // where the antecedent ends. The two agree only if the antecedent takes no time.
    if (bin.op == ast::BinaryAssertionOperator::Implies && sequences_.isSequence(bin.left)) {
        throw ConvertError("'implies' with a sequence as its left operand is not supported (use "
                           "'|->' to check the right operand where the sequence ends)");
    }
    const bool isNonOverlapped = bin.op == ast::BinaryAssertionOperator::NonOverlappedImplication;

    PastReqs antPast;
    const ir::ExprPtr ant = sequences_.match(bin.left, s.pathCond, s.disableCond, antPast);
    ir::ExprPtr trigger = ir::mkAnd(monitors_.whenHasPast(antPast, s.notDisabled), ant);
    if (isNonOverlapped)
        trigger = monitors_.delay(trigger, 1, 1, s.disableCond);

    PastReqs consPast;
    const auto& rhs = sequences_.unwrap(bin.right);
    if (sequences_.isSequence(rhs)) {
        if (s.prop.kind == ir::Property::Kind::Cover)
            addProperty(s, s.notDisabled, sequences_.match(rhs, trigger, s.disableCond, consPast));
        else
            convertConsequent(sequences_.flatten(rhs), trigger, s, /*recordAntecedent=*/true);
        return;
    }

    ir::ExprPtr cons = sequences_.convertBool(bin.right, consPast);
    if (isNonOverlapped) {
        addProperty(s, monitors_.whenHasPast(consPast, ir::mkAnd(s.notDisabled, trigger)),
                    std::move(cons));
        return;
    }
    PastReqs allPast = antPast;
    allPast.merge(consPast);
    s.prop.antecedent = ant;
    addProperty(s, monitors_.whenHasPast(allPast, s.notDisabled), ir::mkImplies(ant, cons));
}

void AssertionConverter::convertConsequent(const std::vector<SequenceStep>& steps,
                                           const ir::ExprPtr& trigger, Spec& s,
                                           bool recordAntecedent) {
    for (size_t i = 0; i + 1 < steps.size(); ++i) {
        if (steps[i].dMin != steps[i].dMax) {
            throw ConvertError("a ranged delay in a consequent is supported only before the last "
                               "step of the sequence");
        }
    }

    // A single step with a fixed delay is a plain implication.
    if (steps.size() == 1 && steps[0].dMin == steps[0].dMax) {
        const auto& step = steps[0];
        const ir::ExprPtr start = monitors_.delay(trigger, step.dMin, step.dMax, s.disableCond);
        PastReqs past;
        ir::ExprPtr cond = sequences_.convertStep(*step.expr, past);
        addProperty(s, monitors_.whenHasPast(past, ir::mkAnd(s.notDisabled, start)),
                    std::move(cond));
        return;
    }

    // Every step with a fixed delay must hold when its turn comes; the last one may wait.
    ir::ExprPtr start = trigger;
    ir::ExprPtr allOk = ir::mkTrue();
    for (const auto& step : steps) {
        PastReqs past;
        const ir::ExprPtr cond = sequences_.convertStep(*step.expr, past);
        if (step.dMin == step.dMax) {
            start = monitors_.delay(start, step.dMin, step.dMax, s.disableCond);
            allOk = ir::mkAnd(allOk, ir::mkImplies(monitors_.whenHasPast(past, start), cond));
        } else {
            const ir::ExprPtr met =
                past.empty() ? cond : ir::mkAnd(monitors_.hasPast(past), cond);
            allOk = ir::mkAnd(allOk, checkWindow(step, start, met, s));
        }
    }
    if (recordAntecedent)
        s.prop.antecedent = trigger;
    addProperty(s, s.notDisabled, allOk);
}

ir::ExprPtr AssertionConverter::checkWindow(const SequenceStep& step, const ir::ExprPtr& trigger,
                                            const ir::ExprPtr& cond, const Spec& s) {
    // A shift register of pending obligations, so that attempts may overlap. An obligation that is
    // still unmet after dMax cycles is a failure.
    const ir::ExprPtr unmet = ir::mkNot(cond);
    ir::ExprPtr pending = step.dMin == 0 ? ir::mkAnd(trigger, unmet) : trigger;
    for (uint32_t k = 1; k <= step.dMax; ++k) {
        const ir::ExprPtr reg =
            ts().ref(ctx_.synthesizeObligation("win", ir::mkAnd(s.notDisabled, pending)));
        pending = k >= step.dMin ? ir::mkAnd(reg, unmet) : reg;
    }
    return ir::mkNot(pending);
}

} // namespace formalrnm::frontend
