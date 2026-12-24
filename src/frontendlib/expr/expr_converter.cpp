// SPDX-License-Identifier: MIT
#include "expr_converter.hpp"

#include "const_eval.hpp"
#include "convert.hpp"
#include "operators.hpp"
#include "real_literal.hpp"
#include "type_converter.hpp"

#include <slang/ast/EvalContext.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/expressions/ConversionExpression.h>
#include <slang/ast/expressions/LiteralExpressions.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/MemberSymbols.h>
#include <slang/ast/symbols/ParameterSymbols.h>
#include <slang/ast/symbols/SubroutineSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>
#include <slang/numeric/ConstantValue.h>
#include <slang/numeric/SVInt.h>

#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

ir::Sort resultSortOf(const ast::Expression& expr) {
    const auto sort = TypeConverter::typeToSort(*expr.type);
    if (!sort)
        throw ConvertError("unsupported result type of an expression");
    return *sort;
}

} // namespace

ExprConverter::ExprConverter(ConvertContext& ctx)
    : AstConverterBase(ctx), dynamicIndex_(ctx, *this), paths_(ctx, *this, dynamicIndex_),
      aggregates_(ctx, *this, dynamicIndex_, paths_),
      selects_(ctx, *this, dynamicIndex_, paths_, aggregates_), matcher_(ctx, *this),
      systemFunctions_(ctx, *this) {}

ir::ExprPtr ExprConverter::convert(const ast::Expression& expr, const Env& env) {
    try {
        return convertNode(expr, env);
    } catch (const ConvertError& err) {
        ctx_.diag().rethrowWithLocation(err, expr.sourceRange.start());
    }
}

ir::ExprPtr ExprConverter::convertNode(const ast::Expression& expr, const Env& env) {
    switch (expr.kind) {
        case ast::ExpressionKind::IntegerLiteral:
            return convertInteger(expr.as<ast::IntegerLiteral>().getValue(), expr);
        case ast::ExpressionKind::UnbasedUnsizedIntegerLiteral:
            return convertInteger(expr.as<ast::UnbasedUnsizedIntegerLiteral>().getValue(), expr);
        case ast::ExpressionKind::RealLiteral:
            return ir::mkReal(exactRealText(expr.as<ast::RealLiteral>().getValue()));
        case ast::ExpressionKind::StringLiteral: // a packed array of characters (IEEE 1800 §5.9)
            return convertInteger(expr.as<ast::StringLiteral>().getIntValue().integer(), expr);
        case ast::ExpressionKind::NamedValue:
        case ast::ExpressionKind::HierarchicalValue:
            return convertNamedValue(expr.as<ast::ValueExpressionBase>(), env);
        case ast::ExpressionKind::Conversion:
            return convertConversion(expr.as<ast::ConversionExpression>(), env);
        case ast::ExpressionKind::UnaryOp: {
            const auto& unary = expr.as<ast::UnaryExpression>();
            return buildUnaryOp(unary.op, convert(unary.operand(), env));
        }
        case ast::ExpressionKind::BinaryOp:
            return convertBinary(expr.as<ast::BinaryExpression>(), env);
        case ast::ExpressionKind::Inside:
            return convertInside(expr.as<ast::InsideExpression>(), env);
        case ast::ExpressionKind::ConditionalOp:
            return convertConditional(expr.as<ast::ConditionalExpression>(), env);
        case ast::ExpressionKind::Concatenation:
            return convertConcatenation(expr.as<ast::ConcatenationExpression>(), env);
        case ast::ExpressionKind::Replication:
            return convertReplication(expr.as<ast::ReplicationExpression>(), env);
        case ast::ExpressionKind::ElementSelect:
            return selects_.convertElement(expr.as<ast::ElementSelectExpression>(), env);
        case ast::ExpressionKind::RangeSelect:
            return selects_.convertRange(expr.as<ast::RangeSelectExpression>(), env);
        case ast::ExpressionKind::MemberAccess:
            return selects_.convertMember(expr.as<ast::MemberAccessExpression>(), env);
        case ast::ExpressionKind::SimpleAssignmentPattern:
        case ast::ExpressionKind::StructuredAssignmentPattern:
        case ast::ExpressionKind::ReplicatedAssignmentPattern:
            return convertPackedPattern(
                static_cast<const ast::AssignmentPatternExpressionBase&>(expr), env);
        case ast::ExpressionKind::LValueReference:
            if (!ctx_.activeLValue())
                throw ConvertError("unexpected LValueReference outside compound assignment");
            return ctx_.activeLValue();
        case ast::ExpressionKind::Call:
            return convertCall(expr.as<ast::CallExpression>(), env);
        default: throw ConvertError("unsupported expression kind in FormalRNM subset");
    }
}

ir::ExprPtr ExprConverter::convertInteger(const slang::SVInt& sv, const ast::Expression& expr) {
    if (!sv.hasUnknown() || rejectUnknowns_)
        return TypeConverter::svIntToIr(sv);

    const uint32_t w = static_cast<uint32_t>(sv.getBitWidth());
    const ir::Sort sort = ir::Sort::bv(w, sv.isSigned());
    std::vector<bool> known(w, false);
    std::vector<bool> unknownMask(w, false);
    bool allUnknown = true;
    for (uint32_t i = 0; i < w; ++i) {
        auto bit = sv[static_cast<int32_t>(i)];
        unknownMask[i] = bit.isUnknown();
        known[i] = !bit.isUnknown() && bit.value == 1;
        allUnknown = allUnknown && bit.isUnknown();
    }
    ir::ExprPtr x =
        ts().ref(ctx_.synthesizeUnknown(sort, ctx_.locString(expr.sourceRange.start())));
    if (allUnknown)
        return x;
    x = ir::mkExpr(ir::Op::BitAnd, sort, {x, ir::mkBV(std::move(unknownMask), sort.isSigned)});
    return ir::mkExpr(ir::Op::BitOr, sort, {x, ir::mkBV(std::move(known), sort.isSigned)});
}

ir::ExprPtr ExprConverter::convertNamedValue(const ast::ValueExpressionBase& expr, const Env& env) {
    switch (expr.symbol.kind) {
        case ast::SymbolKind::Parameter: {
            const auto& cv = expr.symbol.as<ast::ParameterSymbol>().getValue();
            return cv.isInteger() ? convertInteger(cv.integer(), expr)
                                  : TypeConverter::constantToIr(cv);
        }
        case ast::SymbolKind::EnumValue:
            return TypeConverter::constantToIr(
                expr.symbol.as<ast::EnumValueSymbol>().getValue());
        case ast::SymbolKind::Genvar: {
            ast::EvalContext evalCtx(ctx_.topInstance());
            return TypeConverter::constantToIr(expr.eval(evalCtx));
        }
        default: return ctx_.readSymbol(expr.symbol, env);
    }
}

ir::ExprPtr ExprConverter::convertConversion(const ast::ConversionExpression& expr,
                                             const Env& env) {
    const auto target = TypeConverter::typeToSort(*expr.type);
    if (!target)
        throw ConvertError("unsupported conversion target type");
    const ir::ExprPtr operand = convert(expr.operand(), env);
    return expr.conversionKind == ast::ConversionKind::Propagated
               ? propagateSort(operand, *target)
               : TypeConverter::coerceSort(operand, *target);
}

ir::ExprPtr ExprConverter::convertBinary(const ast::BinaryExpression& expr, const Env& env) {
    using BO = ast::BinaryOperator;
    if (expr.op == BO::WildcardEquality || expr.op == BO::WildcardInequality) {
        const ir::ExprPtr match =
            matchItem(convert(expr.left(), env), expr.right(), WildcardMode::XAndZ, env);
        return expr.op == BO::WildcardEquality ? match : ir::mkNot(match);
    }
    // `===` / `!==` observe X/Z bits directly, so X must not become an arbitrary value.
    const bool observesX = expr.op == BO::CaseEquality || expr.op == BO::CaseInequality;
    const ScopedValue<bool> rejectScope(rejectUnknowns_, rejectUnknowns_ || observesX);
    const ir::ExprPtr l = convert(expr.left(), env);

    // The right operand of a short-circuit operator (IEEE 1800 §11.4.7) is evaluated only if it
    // matters, so a guard like `i > 0 && arr[i - 1] > 0.0` never touches an index out of bounds.
    ir::ExprPtr path = ctx_.pathCond();
    if (expr.op == BO::LogicalAnd || expr.op == BO::LogicalImplication ||
        expr.op == BO::LogicalOr) {
        const bool continuesIf = expr.op != BO::LogicalOr;
        const ir::ExprPtr cond = TypeConverter::toBool(l);
        if (const auto known = frontend::evalConstInt(cond); known && (*known != 0) != continuesIf)
            return expr.op == BO::LogicalAnd ? ir::mkFalse() : ir::mkTrue();
        path = ir::mkAnd(path, continuesIf ? cond : ir::mkNot(cond));
    }
    const ConvertContext::PathScope pathScope(ctx_, std::move(path));
    if (expr.op == BO::Power)
        return convertPower(expr, l, env);
    return buildBinaryOp(ts(), expr.op, l, convert(expr.right(), env));
}

ir::ExprPtr ExprConverter::convertPower(const ast::BinaryExpression& expr, const ir::ExprPtr& base,
                                        const Env& env) {
    constexpr int64_t kMaxExponent = 64;
    const ir::Sort resultSort = resultSortOf(expr);
    ast::EvalContext evalCtx(ctx_.topInstance());
    if (auto cv = expr.eval(evalCtx); cv.isReal() || (cv.isInteger() && !cv.hasUnknown()))
        return TypeConverter::coerceSort(TypeConverter::constantToIr(cv), resultSort);

    std::optional<int64_t> n;
    if (auto e = expr.right().eval(evalCtx); e.isReal()) {
        const double d = e.real();
        if (d == std::floor(d) && std::abs(d) <= static_cast<double>(kMaxExponent))
            n = static_cast<int64_t>(d);
    } else if (e.isInteger()) {
        n = e.integer().as<int64_t>();
    } else {
        // For example the variable of an unrolled loop. A real base converts the exponent to real.
        const ast::Expression* exponent = &expr.right();
        while (!exponent->type->isIntegral() && exponent->kind == ast::ExpressionKind::Conversion)
            exponent = &exponent->as<ast::ConversionExpression>().operand();
        if (exponent->type->isIntegral())
            n = evalConstInt(*exponent, env);
    }
    const int64_t minExponent = resultSort.isReal() ? -kMaxExponent : 0;
    if (!n || *n < minExponent || *n > kMaxExponent)
        throw ConvertError("'**' requires a constant integer exponent between " +
                           std::to_string(minExponent) + " and " + std::to_string(kMaxExponent));
    const ir::ExprPtr one = resultSort.isReal()
                                ? ir::mkReal("1.0")
                                : ir::mkBV(1, resultSort.width, resultSort.isSigned);
    ir::ExprPtr x = TypeConverter::coerceSort(base, resultSort);
    if (*n < 0)
        x = buildBinaryOp(ts(), ast::BinaryOperator::Divide, one, x);
    ir::ExprPtr acc = one;
    for (int64_t i = 0; i < std::abs(*n); ++i)
        acc = i == 0 ? x : buildBinaryOp(ts(), ast::BinaryOperator::Multiply, acc, x);
    return acc;
}

ir::ExprPtr ExprConverter::convertInside(const ast::InsideExpression& expr, const Env& env) {
    const ir::ExprPtr value = convert(expr.left(), env);
    ir::ExprPtr match = ir::mkFalse();
    for (const auto* item : expr.rangeList())
        match = ir::mkOr(match, matchItem(value, *item, WildcardMode::XAndZ, env));
    return match;
}

ir::ExprPtr ExprConverter::convertCondition(const ast::ConditionalExpression& expr,
                                            const Env& env) {
    ir::ExprPtr cond = ir::mkTrue();
    for (const auto& item : expr.conditions)
        cond = ir::mkAnd(cond, TypeConverter::toBool(convert(*item.expr, env)));
    return cond;
}

ir::ExprPtr ExprConverter::convertConditional(const ast::ConditionalExpression& expr,
                                              const Env& env) {
    const ir::Sort sort = resultSortOf(expr);
    const ir::ExprPtr cond = convertCondition(expr, env);
    if (auto cv = frontend::evalConstInt(cond))
        return TypeConverter::coerceSort(convert(*cv != 0 ? expr.left() : expr.right(), env), sort);
    auto branch = [&](const ast::Expression& e, const ir::ExprPtr& taken) {
        ConvertContext::PathScope pathScope(ctx_, ir::mkAnd(ctx_.pathCond(), taken));
        return TypeConverter::coerceSort(convert(e, env), sort);
    };
    const ir::ExprPtr tVal = branch(expr.left(), cond);
    const ir::ExprPtr fVal = branch(expr.right(), ir::mkNot(cond));
    return ir::mkIte(cond, tVal, fVal);
}

ir::ExprPtr ExprConverter::convertConcatenation(const ast::ConcatenationExpression& expr,
                                                const Env& env) {
    std::vector<ir::ExprPtr> parts;
    uint32_t totalW = 0;
    for (const auto* op : expr.operands()) {
        ir::ExprPtr p = convert(*op, env);
        if (!p->sort.isBV())
            throw ConvertError("non-bitvector operand in concatenation");
        totalW += p->sort.width;
        parts.push_back(std::move(p));
    }
    return ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, false), std::move(parts));
}

ir::ExprPtr ExprConverter::convertReplication(const ast::ReplicationExpression& expr,
                                              const Env& env) {
    auto cnt = evalConstInt(expr.count(), env);
    if (!cnt || *cnt <= 0)
        throw ConvertError("replication count must be a positive constant");
    ir::ExprPtr inner = convert(expr.concat(), env);
    if (!inner->sort.isBV())
        throw ConvertError("non-bitvector operand in replication");
    std::vector<ir::ExprPtr> parts(static_cast<size_t>(*cnt), inner);
    uint32_t totalW = inner->sort.width * static_cast<uint32_t>(*cnt);
    return ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, false), std::move(parts));
}

ir::ExprPtr ExprConverter::convertPackedPattern(const ast::AssignmentPatternExpressionBase& pattern,
                                                const Env& env) {
    const auto& canon = pattern.type->getCanonicalType();
    auto targetSort = TypeConverter::typeToSort(canon);
    if (!targetSort || !targetSort->isBV())
        throw ConvertError("unsupported assignment pattern in scalar context");

    auto elems = pattern.elements();
    if (canon.kind == ast::SymbolKind::PackedStructType) {
        const auto& st = canon.as<ast::PackedStructType>();
        ir::ExprPtr acc = TypeConverter::defaultZero(*targetSort);
        uint32_t fieldIdx = 0;
        for (const auto& member : st.membersOfType<ast::FieldSymbol>()) {
            if (fieldIdx >= elems.size())
                throw ConvertError("packed struct assignment pattern field count mismatch");
            ir::ExprPtr fv = convert(*elems[fieldIdx++], env);
            uint32_t lo = static_cast<uint32_t>(member.bitOffset);
            uint32_t w = static_cast<uint32_t>(member.getType().getBitWidth());
            acc = TypeConverter::replaceSlice(acc, targetSort->width, lo + w - 1, lo, fv);
        }
        return acc;
    }

    if (canon.kind == ast::SymbolKind::PackedArrayType) {
        const auto& arr = canon.as<ast::PackedArrayType>();
        uint32_t elemW = static_cast<uint32_t>(arr.elementType.getBitWidth());
        std::vector<ir::ExprPtr> parts;
        parts.reserve(elems.size());
        for (const auto* e : elems)
            parts.push_back(
                TypeConverter::coerceSort(convert(*e, env), ir::Sort::bv(elemW, false)));
        if (parts.empty())
            return TypeConverter::defaultZero(*targetSort);
        return TypeConverter::coerceSort(
            ir::mkExpr(ir::Op::Concat, ir::Sort::bv(targetSort->width), std::move(parts)),
            *targetSort);
    }

    throw ConvertError("unsupported packed assignment pattern type");
}

ir::ExprPtr ExprConverter::convertCall(const ast::CallExpression& call, const Env& env) {
    if (call.isSystemCall())
        return systemFunctions_.convert(call, env);
    const auto leaves = convertFunctionCall(call, env);
    if (leaves.size() != 1 || !leaves[0].first.empty())
        throw ConvertError("non-scalar function call used in scalar context: " +
                           std::string(call.getSubroutineName()));
    return leaves[0].second;
}

LeafValueList ExprConverter::convertFunctionCall(const ast::CallExpression& call, const Env& env) {
    if (!inliner_)
        throw ConvertError("internal error: no function inliner for user function call");

    const auto* sub = std::get<const ast::SubroutineSymbol*>(call.subroutine);
    if (!sub)
        throw ConvertError("invalid subroutine call target");

    auto args = call.arguments();
    std::vector<LeafValueList> argVals;
    argVals.reserve(args.size());
    for (const auto* arg : args) {
        if (!arg || arg->kind == ast::ExpressionKind::EmptyArgument)
            throw ConvertError("missing argument in function call: " + std::string(sub->name));
        argVals.push_back(convertAggregate(*arg, env));
    }

    return inliner_->inlineCall(*sub, argVals, env);
}

std::optional<int64_t> ExprConverter::evalConstInt(const ast::Expression& expr, const Env& env) {
    if (auto c = ctx_.evalConstInt(expr))
        return c;
    return frontend::evalConstInt(convert(expr, env));
}

} // namespace formalrnm::frontend
