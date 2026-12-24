// SPDX-License-Identifier: MIT
#include "select_converter.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>

#include <algorithm>
#include <string>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

const ir::ExprPtr& onlyLeaf(const LeafValueList& leaves) {
    if (leaves.size() != 1 || !leaves[0].first.empty())
        throw ConvertError("array element used as a scalar is an aggregate");
    return leaves[0].second;
}

} // namespace

ir::ExprPtr SelectConverter::extract(const ast::Expression& value, uint32_t lo,
                                     const ast::Type& type, const Env& env) {
    const uint32_t width = static_cast<uint32_t>(type.getBitWidth());
    ir::ExprPtr bits = ir::mkExtract(expr_.convert(value, env), lo + width - 1, lo);
    if (auto sort = TypeConverter::typeToSort(type))
        return TypeConverter::coerceSort(bits, *sort);
    return bits;
}

ir::ExprPtr SelectConverter::convertElement(const ast::ElementSelectExpression& sel,
                                            const Env& env) {
    const auto idx = expr_.evalConstInt(sel.selector(), env);
    if (!idx)
        return onlyLeaf(aggregates_.convertDynamicElement(sel, env));

    const auto index = static_cast<int32_t>(*idx);
    const auto& canon = sel.value().type->getCanonicalType();
    const bool isDynamicArray = canon.kind == ast::SymbolKind::DynamicArrayType;
    if (isDynamicArray || canon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType) {
        if (!isDynamicArray &&
            !canon.as<ast::FixedSizeUnpackedArrayType>().range.containsPoint(index))
            throw ConvertError("unpacked array index out of bounds");
        if (const auto path = paths_.tryResolve(sel, env))
            return ctx_.readSymbol(*path->root, env, path->unpackedPath);
        if (isDynamicArray)
            throw ConvertError("unsupported dynamic array element select expression");
        return onlyLeaf(aggregates_.convertChild(sel.value(), PathStep::makeIndex(index), env));
    }

    const auto range = sel.value().type->getFixedRange();
    if (!range.containsPoint(index))
        throw ConvertError("packed element-select index out of bounds");
    const uint32_t width = static_cast<uint32_t>(sel.type->getBitWidth());
    return extract(sel.value(), static_cast<uint32_t>(range.translateIndex(index)) * width,
                   *sel.type, env);
}

ir::ExprPtr SelectConverter::convertRange(const ast::RangeSelectExpression& sel, const Env& env) {
    if (sel.getSelectionKind() != ast::RangeSelectionKind::Simple &&
        !expr_.evalConstInt(sel.left(), env))
        return convertDynamicRange(sel, env);
    const ir::ExprPtr value = expr_.convert(sel.value(), env);
    const auto [hi, lo] = paths_.evalRangeBounds(sel, env);
    const uint32_t elemWidth = packedElementWidth(*sel.value().type);
    return ir::mkExtract(value, (hi + 1) * elemWidth - 1, lo * elemWidth);
}

ir::ExprPtr SelectConverter::convertDynamicRange(const ast::RangeSelectExpression& sel,
                                                 const Env& env) {
    const ir::ExprPtr value = expr_.convert(sel.value(), env);
    const auto choices = dynamicIndex_.sliceChoices(sel, env);
    const uint32_t width = static_cast<uint32_t>(sel.type->getBitWidth());
    // A slice that is partly out of range reads as arbitrary, like its missing bits.
    auto isWhole = [&](const SliceChoice& c) { return c.hi - c.lo + 1 == width; };
    ir::ExprPtr acc;
    if (!choices.exhaustive || !std::all_of(choices.slices.begin(), choices.slices.end(), isWhole))
        acc = dynamicIndex_.outOfRangeRead(ir::Sort::bv(width), sel);
    for (const auto& c : choices.slices) {
        if (!isWhole(c))
            continue;
        ir::ExprPtr bits = ir::mkExtract(value, c.hi, c.lo);
        acc = acc ? ir::mkIte(c.cond, bits, acc) : bits;
    }
    return acc;
}

ir::ExprPtr SelectConverter::convertMember(const ast::MemberAccessExpression& mem, const Env& env) {
    const auto& canon = mem.value().type->getCanonicalType();
    if (canon.kind == ast::SymbolKind::PackedStructType) {
        const auto& field = mem.member.as<ast::FieldSymbol>();
        return extract(mem.value(), static_cast<uint32_t>(field.bitOffset), field.getType(), env);
    }
    if (canon.kind == ast::SymbolKind::UnpackedStructType) {
        if (const auto path = paths_.tryResolve(mem, env))
            return ctx_.readSymbol(*path->root, env, path->unpackedPath);
        return onlyLeaf(aggregates_.convertChild(
            mem.value(), PathStep::makeField(std::string(mem.member.name)), env));
    }
    throw ConvertError("unsupported member access base type");
}

} // namespace formalrnm::frontend
