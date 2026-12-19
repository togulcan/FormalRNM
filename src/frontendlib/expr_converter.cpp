// SPDX-License-Identifier: MIT
#include "expr_converter.hpp"

#include "convert.hpp"
#include "type_converter.hpp"

#include <slang/ast/EvalContext.h>
#include <slang/ast/Expression.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/expressions/ConversionExpression.h>
#include <slang/ast/expressions/LiteralExpressions.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/ParameterSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>
#include <slang/numeric/ConstantValue.h>

#include <algorithm>
#include <string>
#include <vector>

namespace formalrnm::frontend {

namespace ast = slang::ast;

ExprConverter::ExprConverter(ConvertContext& ctx) : AstConverterBase(ctx) {}

ir::ExprPtr ExprConverter::convertBinaryOp(ast::BinaryOperator op, const ir::ExprPtr& rawL,
                                           const ir::ExprPtr& rawR, const ir::Sort& resultSort) {
    using BO = ast::BinaryOperator;

    // Logical operators work on 1-bit booleans regardless of operand widths/sorts.
    if (op == BO::LogicalAnd)
        return ir::mkAnd(TypeConverter::toBool(rawL), TypeConverter::toBool(rawR));
    if (op == BO::LogicalOr)
        return ir::mkOr(TypeConverter::toBool(rawL), TypeConverter::toBool(rawR));
    if (op == BO::LogicalImplication)
        return ir::mkImplies(TypeConverter::toBool(rawL), TypeConverter::toBool(rawR));
    if (op == BO::LogicalEquivalence) {
        return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(),
                          {TypeConverter::toBool(rawL), TypeConverter::toBool(rawR)});
    }

    // Shifts preserve LHS sort.
    if (op == BO::LogicalShiftLeft || op == BO::ArithmeticShiftLeft)
        return ir::mkExpr(ir::Op::Shl, rawL->sort, {rawL, rawR});
    if (op == BO::LogicalShiftRight)
        return ir::mkExpr(ir::Op::LShr, rawL->sort, {rawL, rawR});
    if (op == BO::ArithmeticShiftRight)
        return ir::mkExpr(ir::Op::AShr, rawL->sort, {rawL, rawR});

    // Align operand sorts for arithmetic / bitwise / comparisons.
    ir::Sort commonSort = rawL->sort;
    if (rawL->sort.isReal() || rawR->sort.isReal()) {
        commonSort = ir::Sort::real();
    } else {
        uint32_t w = std::max(rawL->sort.width, rawR->sort.width);
        bool isSigned = rawL->sort.isSigned && rawR->sort.isSigned;
        commonSort = ir::Sort::bv(w, isSigned);
    }
    ir::ExprPtr l = TypeConverter::coerceSort(rawL, commonSort);
    ir::ExprPtr r = TypeConverter::coerceSort(rawR, commonSort);

    switch (op) {
        case BO::Add: return ir::mkExpr(ir::Op::Add, commonSort, {l, r});
        case BO::Subtract: return ir::mkExpr(ir::Op::Sub, commonSort, {l, r});
        case BO::Multiply: return ir::mkExpr(ir::Op::Mul, commonSort, {l, r});
        case BO::Divide: return ir::mkExpr(ir::Op::Div, commonSort, {l, r});
        case BO::Mod: return ir::mkExpr(ir::Op::Mod, commonSort, {l, r});
        case BO::BinaryAnd: return ir::mkExpr(ir::Op::BitAnd, commonSort, {l, r});
        case BO::BinaryOr: return ir::mkExpr(ir::Op::BitOr, commonSort, {l, r});
        case BO::BinaryXor: return ir::mkExpr(ir::Op::BitXor, commonSort, {l, r});
        case BO::BinaryXnor:
            return ir::mkExpr(ir::Op::BitNot, commonSort,
                              {ir::mkExpr(ir::Op::BitXor, commonSort, {l, r})});
        case BO::Equality:
        case BO::CaseEquality:
            return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {l, r});
        case BO::Inequality:
        case BO::CaseInequality:
            return ir::mkExpr(ir::Op::Ne, ir::Sort::boolean(), {l, r});
        case BO::LessThan: return ir::mkExpr(ir::Op::Lt, ir::Sort::boolean(), {l, r});
        case BO::LessThanEqual: return ir::mkExpr(ir::Op::Le, ir::Sort::boolean(), {l, r});
        case BO::GreaterThan: return ir::mkExpr(ir::Op::Gt, ir::Sort::boolean(), {l, r});
        case BO::GreaterThanEqual: return ir::mkExpr(ir::Op::Ge, ir::Sort::boolean(), {l, r});
        default:
            (void)resultSort;
            throw ConvertError("unsupported binary operator");
    }
}

ir::ExprPtr ExprConverter::convert(const ast::Expression& expr, const ConvertContext::Env& env) {
    switch (expr.kind) {
        case ast::ExpressionKind::IntegerLiteral:
            return TypeConverter::svIntToIr(expr.as<ast::IntegerLiteral>().getValue());

        case ast::ExpressionKind::UnbasedUnsizedIntegerLiteral:
            return TypeConverter::svIntToIr(expr.as<ast::UnbasedUnsizedIntegerLiteral>().getValue());

        case ast::ExpressionKind::RealLiteral:
            return ir::mkReal(
                TypeConverter::doubleToExactRealText(expr.as<ast::RealLiteral>().getValue()));

        case ast::ExpressionKind::NamedValue:
        case ast::ExpressionKind::HierarchicalValue:
            return convertNamedValue(expr.as<ast::ValueExpressionBase>(), expr, env);

        case ast::ExpressionKind::Conversion: {
            const auto& conv = expr.as<ast::ConversionExpression>();
            auto targetSort = TypeConverter::typeToSort(*conv.type);
            if (!targetSort)
                throw ConvertError("unsupported conversion target type");
            return TypeConverter::coerceSort(convert(conv.operand(), env), *targetSort);
        }

        case ast::ExpressionKind::UnaryOp:
            return convertUnaryOp(expr.as<ast::UnaryExpression>(), env);

        case ast::ExpressionKind::BinaryOp: {
            const auto& b = expr.as<ast::BinaryExpression>();
            auto resSort = TypeConverter::typeToSort(*b.type);
            if (!resSort)
                throw ConvertError("unsupported binary expression result type");
            ir::ExprPtr l = convert(b.left(), env);
            ir::ExprPtr r = convert(b.right(), env);
            return convertBinaryOp(b.op, l, r, *resSort);
        }

        case ast::ExpressionKind::ConditionalOp:
            return convertConditionalOp(expr.as<ast::ConditionalExpression>(), env);

        case ast::ExpressionKind::Concatenation:
            return convertConcatenation(expr.as<ast::ConcatenationExpression>(), env);

        case ast::ExpressionKind::Replication:
            return convertReplication(expr.as<ast::ReplicationExpression>(), env);

        case ast::ExpressionKind::ElementSelect:
            return convertElementSelect(expr.as<ast::ElementSelectExpression>(), env);

        case ast::ExpressionKind::RangeSelect:
            return convertRangeSelect(expr.as<ast::RangeSelectExpression>(), env);

        case ast::ExpressionKind::LValueReference:
            if (!ctx_.activeLValue())
                throw ConvertError("unexpected LValueReference outside compound assignment");
            return ctx_.activeLValue();

        case ast::ExpressionKind::Call: {
            const auto& call = expr.as<ast::CallExpression>();
            if (!call.isSystemCall())
                throw ConvertError("user-defined function calls are not supported yet");
            return convertSystemCall(call, env);
        }

        default:
            throw ConvertError("unsupported expression kind in FormalRNM subset");
    }
}

ir::ExprPtr ExprConverter::convertNamedValue(const ast::ValueExpressionBase& nv,
                                             const ast::Expression& expr,
                                             const ConvertContext::Env& env) {
    if (nv.symbol.kind == ast::SymbolKind::Parameter)
        return TypeConverter::constantToIr(nv.symbol.as<ast::ParameterSymbol>().getValue());
    if (nv.symbol.kind == ast::SymbolKind::EnumValue)
        return TypeConverter::constantToIr(nv.symbol.as<ast::EnumValueSymbol>().getValue());
    if (nv.symbol.kind == ast::SymbolKind::Genvar) {
        ast::EvalContext evalCtx(ctx_.topInstance());
        return TypeConverter::constantToIr(expr.eval(evalCtx));
    }
    return ctx_.readSymbol(nv.symbol, env);
}

ir::ExprPtr ExprConverter::convertUnaryOp(const ast::UnaryExpression& u,
                                          const ConvertContext::Env& env) {
    ir::ExprPtr a = convert(u.operand(), env);
    using UO = ast::UnaryOperator;
    switch (u.op) {
        case UO::Plus: return a;
        case UO::Minus: return ir::mkExpr(ir::Op::Neg, a->sort, {a});
        case UO::BitwiseNot: return ir::mkExpr(ir::Op::BitNot, a->sort, {a});
        case UO::LogicalNot: return ir::mkNot(TypeConverter::toBool(a));
        case UO::BitwiseAnd: return ir::mkExpr(ir::Op::RedAnd, ir::Sort::boolean(), {a});
        case UO::BitwiseOr: return ir::mkExpr(ir::Op::RedOr, ir::Sort::boolean(), {a});
        case UO::BitwiseXor: return ir::mkExpr(ir::Op::RedXor, ir::Sort::boolean(), {a});
        case UO::BitwiseNand:
            return ir::mkNot(ir::mkExpr(ir::Op::RedAnd, ir::Sort::boolean(), {a}));
        case UO::BitwiseNor:
            return ir::mkNot(ir::mkExpr(ir::Op::RedOr, ir::Sort::boolean(), {a}));
        case UO::BitwiseXnor:
            return ir::mkNot(ir::mkExpr(ir::Op::RedXor, ir::Sort::boolean(), {a}));
        default:
            throw ConvertError("unsupported unary operator");
    }
}

ir::ExprPtr ExprConverter::convertConditionalOp(const ast::ConditionalExpression& c,
                                                const ConvertContext::Env& env) {
    auto resSort = TypeConverter::typeToSort(*c.type);
    if (!resSort)
        throw ConvertError("unsupported conditional expression result type");
    ir::ExprPtr cond = ir::mkTrue();
    for (const auto& item : c.conditions)
        cond = ir::mkAnd(cond, TypeConverter::toBool(convert(*item.expr, env)));
    ir::ExprPtr tVal = TypeConverter::coerceSort(convert(c.left(), env), *resSort);
    ir::ExprPtr fVal = TypeConverter::coerceSort(convert(c.right(), env), *resSort);
    return ir::mkIte(cond, tVal, fVal);
}

ir::ExprPtr ExprConverter::convertConcatenation(const ast::ConcatenationExpression& cat,
                                                const ConvertContext::Env& env) {
    std::vector<ir::ExprPtr> parts;
    uint32_t totalW = 0;
    for (const auto* op : cat.operands()) {
        ir::ExprPtr p = convert(*op, env);
        if (!p->sort.isBV())
            throw ConvertError("non-bitvector operand in concatenation");
        totalW += p->sort.width;
        parts.push_back(std::move(p));
    }
    return ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, false), std::move(parts));
}

ir::ExprPtr ExprConverter::convertReplication(const ast::ReplicationExpression& rep,
                                              const ConvertContext::Env& env) {
    auto cnt = ctx_.evalConstInt(rep.count());
    if (!cnt || *cnt <= 0)
        throw ConvertError("replication count must be a positive constant");
    ir::ExprPtr inner = convert(rep.concat(), env);
    if (!inner->sort.isBV())
        throw ConvertError("non-bitvector operand in replication");
    std::vector<ir::ExprPtr> parts(static_cast<size_t>(*cnt), inner);
    uint32_t totalW = inner->sort.width * static_cast<uint32_t>(*cnt);
    return ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, false), std::move(parts));
}

ir::ExprPtr ExprConverter::convertElementSelect(const ast::ElementSelectExpression& sel,
                                                const ConvertContext::Env& env) {
    ir::ExprPtr val = convert(sel.value(), env);
    auto idx = ctx_.evalConstInt(sel.selector());
    if (!idx)
        throw ConvertError("dynamic bit-select index is not supported yet");
    auto bit = static_cast<uint32_t>(
        sel.value().type->getFixedRange().translateIndex(static_cast<int32_t>(*idx)));
    return ir::mkExtract(val, bit, bit);
}

ir::ExprPtr ExprConverter::convertRangeSelect(const ast::RangeSelectExpression& sel,
                                              const ConvertContext::Env& env) {
    ir::ExprPtr val = convert(sel.value(), env);
    auto [hi, lo] = ctx_.evalRangeBounds(sel);
    return ir::mkExtract(val, hi, lo);
}

ir::ExprPtr ExprConverter::convertSystemCall(const ast::CallExpression& call,
                                             const ConvertContext::Env& env) {
    auto name = call.getSubroutineName();
    auto args = call.arguments();

    if (name == "$itor") {
        if (args.size() != 1)
            throw ConvertError("$itor expects 1 argument");
        ir::ExprPtr a = convert(*args[0], env);
        if (a->sort.isReal())
            return a;
        return ir::mkExpr(ir::Op::IntToReal, ir::Sort::real(), {a});
    }

    if (name == "$rtoi") {
        if (args.size() != 1)
            throw ConvertError("$rtoi expects 1 argument");
        ir::ExprPtr a = TypeConverter::coerceSort(convert(*args[0], env), ir::Sort::real());
        return ir::mkExpr(ir::Op::RealToIntTrunc, ir::Sort::bv(32, true), {a});
    }

    if (name == "$signed") {
        if (args.size() != 1)
            throw ConvertError("$signed expects 1 argument");
        ir::ExprPtr a = convert(*args[0], env);
        if (!a->sort.isBV())
            throw ConvertError("$signed requires a bit-vector operand");
        return TypeConverter::coerceSort(a, ir::Sort::bv(a->sort.width, true));
    }

    if (name == "$unsigned") {
        if (args.size() != 1)
            throw ConvertError("$unsigned expects 1 argument");
        ir::ExprPtr a = convert(*args[0], env);
        if (!a->sort.isBV())
            throw ConvertError("$unsigned requires a bit-vector operand");
        return TypeConverter::coerceSort(a, ir::Sort::bv(a->sort.width, false));
    }

    if (name == "$past") {
        if (args.empty())
            throw ConvertError("$past expects at least 1 argument");
        int64_t ticks = 1;
        if (args.size() >= 2 && args[1]->kind != ast::ExpressionKind::EmptyArgument) {
            auto t = ctx_.evalConstInt(*args[1]);
            if (!t || *t <= 0)
                throw ConvertError("$past number of ticks must be a positive constant");
            ticks = *t;
        }
        ir::ExprPtr cur = convert(*args[0], env);
        for (int64_t i = 0; i < ticks; ++i) {
            auto monId = ctx_.synthesizeMonitor("past", cur->sort, /*init=*/nullptr, cur);
            cur = ts().ref(monId);
        }
        ctx_.markUsedPast();
        return cur;
    }

    throw ConvertError("unsupported system function: " + std::string(name));
}

} // namespace formalrnm::frontend
