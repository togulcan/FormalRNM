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

ir::ExprPtr AssertionConverter::getOrCreateHasPast(const ir::ExprPtr& disableCond) {
    // Per-property valid-previous-cycle monitor: init = 0, next = !disableCond.
    auto id = ctx_.synthesizeMonitor("has_past", ir::Sort::boolean(), ir::mkFalse(),
                                     ir::mkNot(disableCond));
    return ts().ref(id);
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

    // Non-overlapped implication (`ant |=> cons`) synthesizes a 1-cycle monitor.
    if (spec->kind == ast::AssertionExprKind::Binary &&
        spec->as<ast::BinaryAssertionExpr>().op ==
            ast::BinaryAssertionOperator::NonOverlappedImplication) {
        const auto& bin = spec->as<ast::BinaryAssertionExpr>();

        bool antUsedPast = false;
        ir::ExprPtr ant = convertAssertionBool(bin.left, antUsedPast);
        ir::ExprPtr antGuard = notDisabled;
        if (antUsedPast)
            antGuard = ir::mkAnd(antGuard, getOrCreateHasPast(disableCond));

        auto monId = ctx_.synthesizeMonitor("imp", ir::Sort::boolean(), ir::mkFalse(),
                                            ir::mkAnd(antGuard, ant));

        bool consUsedPast = false;
        ir::ExprPtr cons = convertAssertionBool(bin.right, consUsedPast);

        prop.enable = ir::mkAnd(notDisabled, ts().ref(monId));
        prop.cond = cons;
        ctx_.addProperty(std::move(prop));
        return;
    }

    // Top-level overlapped implication (`ant |-> cons` or `ant -> cons`):
    // record `antecedent` for non-vacuous cover hits and assertion vacuity checks.
    if (spec->kind == ast::AssertionExprKind::Binary) {
        const auto& bin = spec->as<ast::BinaryAssertionExpr>();
        if (bin.op == ast::BinaryAssertionOperator::OverlappedImplication ||
            bin.op == ast::BinaryAssertionOperator::Implies) {
            bool usedPast = false;
            ir::ExprPtr l = convertAssertionBool(bin.left, usedPast);
            ir::ExprPtr r = convertAssertionBool(bin.right, usedPast);
            prop.antecedent = l;
            prop.cond = ir::mkImplies(l, r);
            prop.enable =
                usedPast ? ir::mkAnd(notDisabled, getOrCreateHasPast(disableCond)) : notDisabled;
            ctx_.addProperty(std::move(prop));
            return;
        }
    }

    bool usedPast = false;
    ir::ExprPtr cond = convertAssertionBool(*spec, usedPast);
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
