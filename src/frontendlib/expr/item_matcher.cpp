// SPDX-License-Identifier: MIT
#include "item_matcher.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "operators.hpp"
#include "type_converter.hpp"

#include <slang/ast/EvalContext.h>
#include <slang/ast/expressions/ConversionExpression.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/types/Type.h>
#include <slang/numeric/ConstantValue.h>
#include <slang/numeric/SVInt.h>

#include <algorithm>
#include <vector>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

/// Compares with an item that contains X or Z bits.
ir::ExprPtr matchWildcard(const ir::ExprPtr& value, const slang::SVInt& sv, WildcardMode mode) {
    const uint32_t itemW = static_cast<uint32_t>(sv.getBitWidth());
    const uint32_t w = std::max(itemW, value->sort.width);
    const bool isSigned = value->sort.isSigned && sv.isSigned();
    std::vector<bool> care(w, true);
    std::vector<bool> want(w, false);
    for (uint32_t i = 0; i < w; ++i) {
        if (i >= itemW && !isSigned)
            continue; // zero-extended item bits
        auto bit = sv[static_cast<int32_t>(std::min(i, itemW - 1))];
        if (bit.isUnknown()) {
            // SVInt encodes X and Z as distinct sentinel values.
            const bool isZ = bit.value == slang::logic_t::Z_VALUE;
            if (mode == WildcardMode::ZOnly && !isZ)
                return ir::mkFalse(); // a 2-state value never equals an X bit
            care[i] = false;
        } else {
            want[i] = bit.value == 1;
        }
    }
    const ir::Sort s = ir::Sort::bv(w, isSigned);
    ir::ExprPtr masked =
        ir::mkExpr(ir::Op::BitAnd, s,
                   {TypeConverter::coerceSort(value, s), ir::mkBV(std::move(care), isSigned)});
    return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(),
                      {masked, ir::mkBV(std::move(want), isSigned)});
}

} // namespace

ir::ExprPtr ItemMatcher::match(const ir::ExprPtr& value, const ast::Expression& item,
                               WildcardMode mode, const Env& env) {
    const auto rejectScope = expr_.rejectUnknowns();
    if (const auto* range = item.as_if<ast::ValueRangeExpression>())
        return matchRange(value, *range, env);
    if (mode != WildcardMode::None && value->sort.isBV() && item.type->isIntegral()) {
        ast::EvalContext evalCtx(ctx_.topInstance());
        const auto cv = item.eval(evalCtx);
        if (cv && cv.isInteger() && cv.integer().hasUnknown())
            return matchWildcard(value, cv.integer(), mode);
    }
    return buildBinaryOp(ts(), ast::BinaryOperator::Equality, value, expr_.convert(item, env));
}

ir::ExprPtr ItemMatcher::matchRange(const ir::ExprPtr& value,
                                    const ast::ValueRangeExpression& range, const Env& env) {
    if (range.rangeKind != ast::ValueRangeKind::Simple)
        throw ConvertError("tolerance ranges (+/-, +%-) in 'inside' are not supported");
    auto isUnbounded = [](const ast::Expression& bound) {
        const ast::Expression* e = &bound;
        while (e->kind == ast::ExpressionKind::Conversion)
            e = &e->as<ast::ConversionExpression>().operand();
        return e->kind == ast::ExpressionKind::UnboundedLiteral;
    };
    ir::ExprPtr res = ir::mkTrue();
    // `$` denotes the lowest / highest value of the operand type: no constraint.
    if (!isUnbounded(range.left())) {
        res = ir::mkAnd(res, buildBinaryOp(ts(), ast::BinaryOperator::GreaterThanEqual, value,
                                           expr_.convert(range.left(), env)));
    }
    if (!isUnbounded(range.right())) {
        res = ir::mkAnd(res, buildBinaryOp(ts(), ast::BinaryOperator::LessThanEqual, value,
                                           expr_.convert(range.right(), env)));
    }
    return res;
}

} // namespace formalrnm::frontend
