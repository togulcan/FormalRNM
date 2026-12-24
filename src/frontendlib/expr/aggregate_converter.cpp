// SPDX-License-Identifier: MIT
#include "aggregate_converter.hpp"

#include "const_eval.hpp"
#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/CallExpression.h>
#include <slang/ast/expressions/ConversionExpression.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/symbols/ParameterSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace formalrnm::frontend {

namespace ast = slang::ast;

LeafValueList AggregateConverter::convert(const ast::Expression& expr, const Env& env) {
    const auto leaves = TypeConverter::flattenLeaves(*expr.type);
    if (leaves.empty())
        throw ConvertError("unsupported aggregate expression type");

    // Scalar (includes packed structs and packed arrays).
    if (leaves.size() == 1 && leaves[0].suffix.empty()) {
        return {{AggregatePath{},
                 TypeConverter::coerceSort(expr_.convert(expr, env), leaves[0].sort)}};
    }

    switch (expr.kind) {
        case ast::ExpressionKind::Conversion:
            return convert(expr.as<ast::ConversionExpression>().operand(), env);
        case ast::ExpressionKind::ConditionalOp:
            return convertConditional(expr.as<ast::ConditionalExpression>(), env);
        case ast::ExpressionKind::SimpleAssignmentPattern:
        case ast::ExpressionKind::StructuredAssignmentPattern:
        case ast::ExpressionKind::ReplicatedAssignmentPattern:
            return convertPattern(static_cast<const ast::AssignmentPatternExpressionBase&>(expr),
                                  env);
        case ast::ExpressionKind::Call: {
            const auto& call = expr.as<ast::CallExpression>();
            if (call.isSystemCall())
                throw ConvertError("system call cannot produce aggregate value");
            return expr_.convertFunctionCall(call, env);
        }
        case ast::ExpressionKind::NamedValue:
        case ast::ExpressionKind::HierarchicalValue:
        case ast::ExpressionKind::MemberAccess:
        case ast::ExpressionKind::ElementSelect: return convertVariable(expr, env);
        default: throw ConvertError("unsupported aggregate expression kind");
    }
}

LeafValueList AggregateConverter::convertConditional(const ast::ConditionalExpression& expr,
                                                     const Env& env) {
    const ir::ExprPtr cond = expr_.convertCondition(expr, env);
    if (auto cv = evalConstInt(cond))
        return convert(*cv != 0 ? expr.left() : expr.right(), env);
    auto branch = [&](const ast::Expression& e, const ir::ExprPtr& taken) {
        ConvertContext::PathScope pathScope(ctx_, ir::mkAnd(ctx_.pathCond(), taken));
        return convert(e, env);
    };
    const auto tVals = branch(expr.left(), cond);
    const auto fVals = branch(expr.right(), ir::mkNot(cond));
    const auto leaves = TypeConverter::flattenLeaves(*expr.type);
    if (tVals.size() != fVals.size() || tVals.size() != leaves.size())
        throw ConvertError("mismatched aggregate branch shapes in conditional expression");
    LeafValueList out;
    out.reserve(leaves.size());
    for (size_t i = 0; i < leaves.size(); ++i) {
        out.emplace_back(leaves[i].suffix,
                         ir::mkIte(cond, TypeConverter::coerceSort(tVals[i].second, leaves[i].sort),
                                   TypeConverter::coerceSort(fVals[i].second, leaves[i].sort)));
    }
    return out;
}

LeafValueList AggregateConverter::convertPattern(
    const ast::AssignmentPatternExpressionBase& pattern, const Env& env) {
    const auto elems = pattern.elements();
    const auto& canon = pattern.type->getCanonicalType();
    LeafValueList out;
    auto append = [&](const ast::Expression& elem, const AggregatePath& prefix) {
        for (auto& [suffix, val] : convert(elem, env))
            out.emplace_back(prefix.concat(suffix), std::move(val));
    };
    if (canon.kind == ast::SymbolKind::UnpackedStructType) {
        const auto& fields = canon.as<ast::UnpackedStructType>().fields;
        if (elems.size() != fields.size())
            throw ConvertError("assignment pattern field count mismatch");
        for (size_t i = 0; i < fields.size(); ++i)
            append(*elems[i], AggregatePath{}.withField(std::string(fields[i]->name)));
        return out;
    }
    if (canon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType) {
        const auto range = canon.as<ast::FixedSizeUnpackedArrayType>().range;
        if (elems.size() != range.width())
            throw ConvertError("assignment pattern array element count mismatch");
        const int32_t step = range.isDescending() ? -1 : 1;
        int32_t idx = range.left;
        for (size_t i = 0; i < elems.size(); ++i, idx += step)
            append(*elems[i], AggregatePath{}.withIndex(idx));
        return out;
    }
    throw ConvertError("unsupported aggregate assignment pattern type");
}

LeafValueList AggregateConverter::convertVariable(const ast::Expression& expr, const Env& env) {
    if (const auto* nv = expr.as_if<ast::ValueExpressionBase>();
        nv && nv->symbol.kind == ast::SymbolKind::Parameter) {
        return TypeConverter::flattenConstant(*expr.type,
                                              nv->symbol.as<ast::ParameterSymbol>().getValue());
    }
    if (const auto path = paths_.tryResolve(expr, env)) {
        LeafValueList out;
        for (const auto& leaf : TypeConverter::flattenLeaves(*expr.type)) {
            out.emplace_back(leaf.suffix, ctx_.readSymbol(*path->root, env,
                                                          path->unpackedPath.concat(leaf.suffix)));
        }
        return out;
    }
    if (const auto* mem = expr.as_if<ast::MemberAccessExpression>())
        return convertChild(mem->value(), PathStep::makeField(std::string(mem->member.name)), env);
    if (const auto* sel = expr.as_if<ast::ElementSelectExpression>()) {
        const auto idx = expr_.evalConstInt(sel->selector(), env);
        if (!idx)
            return convertDynamicElement(*sel, env);
        const auto index = static_cast<int32_t>(*idx);
        const auto& canon = sel->value().type->getCanonicalType();
        if (canon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType &&
            !canon.as<ast::FixedSizeUnpackedArrayType>().range.containsPoint(index))
            throw ConvertError("unpacked array index out of bounds");
        return convertChild(sel->value(), PathStep::makeIndex(index), env);
    }
    throw ConvertError("unsupported aggregate path expression");
}

LeafValueList AggregateConverter::convertChild(const ast::Expression& base, const PathStep& step,
                                               const Env& env) {
    LeafValueList out;
    for (auto& [suffix, val] : convert(base, env)) {
        if (!suffix.empty() && suffix.steps.front() == step)
            out.emplace_back(suffix.tail(), std::move(val));
    }
    if (out.empty())
        throw ConvertError("failed to resolve aggregate member or element: " +
                           AggregatePath{{step}}.str());
    return out;
}

LeafValueList AggregateConverter::convertDynamicElement(const ast::ElementSelectExpression& sel,
                                                        const Env& env) {
    const auto& baseTy = *sel.value().type;
    const auto& baseCanon = baseTy.getCanonicalType();
    const bool unpacked = baseCanon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType;
    if (!unpacked && !baseCanon.isIntegral())
        throw ConvertError("an index that is not constant is supported only for packed and "
                           "fixed-size unpacked arrays");

    const ir::ExprPtr index = expr_.convert(sel.selector(), env);
    const auto range = unpacked ? baseCanon.as<ast::FixedSizeUnpackedArrayType>().range
                                : baseTy.getFixedRange();
    const auto choices = indexChoices(index, range.lower(), range.upper());

    const auto leaves = TypeConverter::flattenLeaves(*sel.type);
    // Leaf values of each element, in the order of `choices.values`.
    std::vector<std::vector<ir::ExprPtr>> elems;
    elems.reserve(choices.values.size());
    if (unpacked) {
        std::unordered_map<int32_t, std::vector<ir::ExprPtr>> byIndex;
        for (auto& [suffix, val] : convert(sel.value(), env))
            byIndex[suffix.steps.front().index].push_back(std::move(val));
        for (const auto& [_, i] : choices.values)
            elems.push_back(byIndex.at(i));
    } else {
        const ir::ExprPtr base = expr_.convert(sel.value(), env);
        const uint32_t w = static_cast<uint32_t>(sel.type->getBitWidth());
        for (const auto& [_, i] : choices.values) {
            const uint32_t lo = static_cast<uint32_t>(range.translateIndex(i)) * w;
            elems.push_back({ir::mkExtract(base, lo + w - 1, lo)});
        }
    }

    LeafValueList out;
    out.reserve(leaves.size());
    for (size_t k = 0; k < leaves.size(); ++k) {
        ir::ExprPtr acc =
            choices.exhaustive ? nullptr : dynamicIndex_.outOfRangeRead(leaves[k].sort, sel);
        for (size_t i = choices.values.size(); i-- > 0;) {
            ir::ExprPtr v = TypeConverter::coerceSort(elems[i].at(k), leaves[k].sort);
            acc = acc ? ir::mkIte(choices.values[i].first, v, acc) : v;
        }
        out.emplace_back(leaves[k].suffix, std::move(acc));
    }
    return out;
}

} // namespace formalrnm::frontend
