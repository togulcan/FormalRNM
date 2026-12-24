// SPDX-License-Identifier: MIT
#include "operators.hpp"

#include "convert.hpp"
#include "real_arithmetic.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/OperatorExpressions.h>

#include <algorithm>
#include <optional>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

using BO = ast::BinaryOperator;

/// The IR operator for arithmetic, bitwise, and relational operators. X and Z do not exist in the
/// IR, so `===` equals `==`.
std::optional<ir::Op> irOperator(BO op) {
    switch (op) {
        case BO::Add: return ir::Op::Add;
        case BO::Subtract: return ir::Op::Sub;
        case BO::Multiply: return ir::Op::Mul;
        case BO::Divide: return ir::Op::Div;
        case BO::Mod: return ir::Op::Mod;
        case BO::BinaryAnd: return ir::Op::BitAnd;
        case BO::BinaryOr: return ir::Op::BitOr;
        case BO::BinaryXor: return ir::Op::BitXor;
        case BO::Equality:
        case BO::CaseEquality: return ir::Op::Eq;
        case BO::Inequality:
        case BO::CaseInequality: return ir::Op::Ne;
        case BO::LessThan: return ir::Op::Lt;
        case BO::LessThanEqual: return ir::Op::Le;
        case BO::GreaterThan: return ir::Op::Gt;
        case BO::GreaterThanEqual: return ir::Op::Ge;
        default: return std::nullopt;
    }
}

bool isRelational(ir::Op op) {
    return op == ir::Op::Eq || op == ir::Op::Ne || op == ir::Op::Lt || op == ir::Op::Le ||
           op == ir::Op::Gt || op == ir::Op::Ge;
}

} // namespace

ir::ExprPtr propagateSort(const ir::ExprPtr& e, const ir::Sort& target) {
    if (!e->sort.isBV() || !target.isBV() || e->sort.isSigned == target.isSigned)
        return TypeConverter::coerceSort(e, target);
    return TypeConverter::coerceSort(
        TypeConverter::coerceSort(e, ir::Sort::bv(e->sort.width, target.isSigned)), target);
}

ir::ExprPtr buildUnaryOp(ast::UnaryOperator op, const ir::ExprPtr& a) {
    using UO = ast::UnaryOperator;
    switch (op) {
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

ir::ExprPtr buildBinaryOp(const ir::TransitionSystem& ts, BO op, const ir::ExprPtr& rawL,
                          const ir::ExprPtr& rawR) {
    switch (op) {
        // Logical operators work on 1-bit booleans regardless of operand widths/sorts.
        case BO::LogicalAnd:
            return ir::mkAnd(TypeConverter::toBool(rawL), TypeConverter::toBool(rawR));
        case BO::LogicalOr:
            return ir::mkOr(TypeConverter::toBool(rawL), TypeConverter::toBool(rawR));
        case BO::LogicalImplication:
            return ir::mkImplies(TypeConverter::toBool(rawL), TypeConverter::toBool(rawR));
        case BO::LogicalEquivalence:
            return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(),
                              {TypeConverter::toBool(rawL), TypeConverter::toBool(rawR)});

        // Shifts preserve LHS sort. IEEE 1800 §11.4.10: `>>>` sign-fills ONLY when the
        // left operand/result is signed; unsigned `>>>` fills with zeros identically to `>>`.
        case BO::LogicalShiftLeft:
        case BO::ArithmeticShiftLeft: return ir::mkExpr(ir::Op::Shl, rawL->sort, {rawL, rawR});
        case BO::LogicalShiftRight: return ir::mkExpr(ir::Op::LShr, rawL->sort, {rawL, rawR});
        case BO::ArithmeticShiftRight:
            return ir::mkExpr(rawL->sort.isSigned ? ir::Op::AShr : ir::Op::LShr, rawL->sort,
                              {rawL, rawR});
        default: break;
    }

    const bool isReal = rawL->sort.isReal() || rawR->sort.isReal();
    const ir::Sort common = isReal ? ir::Sort::real()
                                   : ir::Sort::bv(std::max(rawL->sort.width, rawR->sort.width),
                                                  rawL->sort.isSigned && rawR->sort.isSigned);
    const ir::ExprPtr l = propagateSort(rawL, common);
    const ir::ExprPtr r = propagateSort(rawR, common);
    const auto irOp = irOperator(op);
    if (isReal) {
        if (!irOp || !RealArithmetic::supports(*irOp))
            throw ConvertError("unsupported real binary operator");
        return RealArithmetic(ts).build(*irOp, l, r);
    }
    if (op == BO::BinaryXnor)
        return ir::mkExpr(ir::Op::BitNot, common, {ir::mkExpr(ir::Op::BitXor, common, {l, r})});
    if (!irOp)
        throw ConvertError("unsupported binary operator");
    return ir::mkExpr(*irOp, isRelational(*irOp) ? ir::Sort::boolean() : common, {l, r});
}

} // namespace formalrnm::frontend
