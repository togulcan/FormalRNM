// SPDX-License-Identifier: MIT
#include "dynamic_index.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"

#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>

#include <algorithm>
#include <limits>
#include <string>

namespace formalrnm::frontend {

namespace ast = slang::ast;

uint32_t packedElementWidth(const ast::Type& type) {
    const auto& canon = type.getCanonicalType();
    if (canon.kind == ast::SymbolKind::PackedArrayType)
        return static_cast<uint32_t>(canon.as<ast::PackedArrayType>().elementType.getBitWidth());
    return 1;
}

IndexChoices indexChoices(const ir::ExprPtr& index, int64_t first, int64_t last) {
    if (!index->sort.isBV())
        throw ConvertError("array index must be integral");
    const uint32_t w = index->sort.width;
    const bool isSigned = index->sort.isSigned;
    const int64_t kMax = std::numeric_limits<int64_t>::max();
    const int64_t maxVal = w >= 63 ? kMax : (int64_t{1} << (isSigned ? w - 1 : w)) - 1;
    const int64_t minVal = !isSigned ? 0 : w > 63 ? -kMax : -(int64_t{1} << (w - 1));

    IndexChoices out;
    out.exhaustive = first <= minVal && maxVal <= last;
    const int64_t lo = std::max(first, minVal);
    const int64_t hi = std::min(last, maxVal);
    if (hi >= lo && hi - lo >= int64_t{kMaxDynamicChoices}) {
        throw ConvertError("an index that is not constant may select at most " +
                           std::to_string(kMaxDynamicChoices) + " elements");
    }
    for (int64_t v = lo; v <= hi; ++v) {
        ir::ExprPtr c;
        if (w > 64) {
            // `mkBV` takes 64 bits: spell out the sign extension of a negative index.
            std::vector<bool> bits(w, v < 0);
            for (uint32_t b = 0; b < 64; ++b)
                bits[b] = ((static_cast<uint64_t>(v) >> b) & 1) != 0;
            c = ir::mkBV(std::move(bits), isSigned);
        } else {
            c = ir::mkBV(static_cast<uint64_t>(v), w, isSigned);
        }
        out.values.emplace_back(ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {index, c}),
                                static_cast<int32_t>(v));
    }
    return out;
}

SliceChoices DynamicIndex::sliceChoices(const ast::RangeSelectExpression& sel, const Env& env) {
    const auto count = expr_.evalConstInt(sel.right(), env);
    if (sel.getSelectionKind() == ast::RangeSelectionKind::Simple || !count || *count <= 0 ||
        !sel.value().type->isIntegral())
        throw ConvertError("non-constant range-select bounds are not supported");

    const auto range = sel.value().type->getFixedRange();
    const int64_t size = range.width();
    const int64_t elemW = packedElementWidth(*sel.value().type);
    const bool up = sel.getSelectionKind() == ast::RangeSelectionKind::IndexedUp;
    // Every base index for which at least one selected element exists.
    const int64_t first = up ? range.lower() - (*count - 1) : range.lower();
    const int64_t last = up ? range.upper() : range.upper() + (*count - 1);
    const auto choices = indexChoices(expr_.convert(sel.left(), env), first, last);

    SliceChoices out;
    out.exhaustive = choices.exhaustive;
    for (const auto& [cond, base] : choices.values) {
        const int64_t a = range.translateIndex(base);
        const int64_t b = range.translateIndex(
            static_cast<int32_t>(up ? base + (*count - 1) : base - (*count - 1)));
        const int64_t lo = std::min(a, b);
        const int64_t hi = std::max(a, b);
        const int64_t clippedLo = std::max<int64_t>(lo, 0);
        const int64_t clippedHi = std::min(hi, size - 1);
        out.slices.push_back({cond, static_cast<uint32_t>((clippedHi + 1) * elemW - 1),
                              static_cast<uint32_t>(clippedLo * elemW),
                              static_cast<uint32_t>((clippedLo - lo) * elemW)});
    }
    return out;
}

ir::ExprPtr DynamicIndex::outOfRangeRead(const ir::Sort& sort, const ast::Expression& expr) {
    const std::string loc = ctx_.locString(expr.sourceRange.start());
    return ctx_.prunableUnknown("out_of_range", sort, loc,
                                "index" + atLocation(loc) +
                                    " can be out of range; the value read is then arbitrary");
}

} // namespace formalrnm::frontend
