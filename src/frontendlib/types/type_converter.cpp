// SPDX-License-Identifier: MIT
#include "type_converter.hpp"

#include "convert.hpp"
#include "real_literal.hpp"

#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>
#include <slang/numeric/ConstantValue.h>
#include <slang/numeric/SVInt.h>

#include <utility>
#include <vector>

namespace formalrnm::frontend {

ir::ExprPtr TypeConverter::svIntToIr(const slang::SVInt& sv) {
    if (sv.hasUnknown()) {
        throw ConvertError("X/Z bits are not supported in this context (2-state FormalRNM IR): " +
                           sv.toString());
    }
    uint32_t w = static_cast<uint32_t>(sv.getBitWidth());
    std::vector<bool> bits(w, false);
    for (uint32_t i = 0; i < w; ++i) {
        auto bit = sv[static_cast<int32_t>(i)];
        bits[i] = (bit.value == 1);
    }
    return ir::mkBV(std::move(bits), sv.isSigned());
}

ir::ExprPtr TypeConverter::constantToIr(const slang::ConstantValue& cv) {
    if (cv.isReal())
        return ir::mkReal(exactRealText(static_cast<double>(cv.real())));
    if (cv.isShortReal())
        return ir::mkReal(exactRealText(static_cast<double>(cv.shortReal())));
    if (cv.isInteger())
        return svIntToIr(cv.integer());
    throw ConvertError("unsupported constant value kind");
}

std::optional<ir::Sort> TypeConverter::typeToSort(const slang::ast::Type& ty) {
    if (ty.isFloating())
        return ir::Sort::real();
    if (ty.isIntegral())
        return ir::Sort::bv(static_cast<uint32_t>(ty.getBitWidth()), ty.isSigned());
    return std::nullopt;
}

namespace {

void flattenLeavesImpl(const slang::ast::Type& ty, const AggregatePath& prefix,
                       std::vector<TypeConverter::LeafSpec>& out) {
    const auto& canon = ty.getCanonicalType();
    if (auto sort = TypeConverter::typeToSort(canon)) {
        out.push_back({prefix, *sort, canon.isFourState()});
        return;
    }

    if (canon.kind == slang::ast::SymbolKind::UnpackedStructType) {
        const auto& st = canon.as<slang::ast::UnpackedStructType>();
        for (const auto* field : st.fields) {
            if (!field)
                continue;
            flattenLeavesImpl(field->getType(), prefix.withField(std::string(field->name)), out);
        }
        return;
    }

    if (canon.kind == slang::ast::SymbolKind::FixedSizeUnpackedArrayType) {
        const auto& arr = canon.as<slang::ast::FixedSizeUnpackedArrayType>();
        const auto range = arr.range;
        const int32_t step = range.isDescending() ? -1 : 1;
        int32_t idx = range.left;
        for (uint32_t count = range.width(); count > 0; --count, idx += step) {
            flattenLeavesImpl(arr.elementType, prefix.withIndex(idx), out);
        }
        return;
    }
}

} // namespace

std::vector<TypeConverter::LeafSpec> TypeConverter::flattenLeaves(const slang::ast::Type& ty) {
    std::vector<LeafSpec> out;
    flattenLeavesImpl(ty, {}, out);
    return out;
}

bool TypeConverter::isAggregate(const slang::ast::Type& ty) {
    const auto leaves = flattenLeaves(ty);
    return leaves.size() > 1 || (!leaves.empty() && !leaves[0].suffix.empty());
}

namespace {

void flattenConstantImpl(const slang::ast::Type& ty, const slang::ConstantValue& cv,
                         const AggregatePath& prefix,
                         std::vector<std::pair<AggregatePath, ir::ExprPtr>>& out) {
    const auto& canon = ty.getCanonicalType();
    if (auto sort = TypeConverter::typeToSort(canon)) {
        out.emplace_back(prefix,
                         TypeConverter::coerceSort(TypeConverter::constantToIr(cv), *sort));
        return;
    }

    if (!cv.isUnpacked())
        throw ConvertError("unsupported constant value for aggregate type");

    auto elems = cv.elements();
    if (canon.kind == slang::ast::SymbolKind::UnpackedStructType) {
        const auto& st = canon.as<slang::ast::UnpackedStructType>();
        if (elems.size() != st.fields.size())
            throw ConvertError("constant struct field count mismatch");
        for (size_t i = 0; i < st.fields.size(); ++i) {
            if (!st.fields[i])
                continue;
            flattenConstantImpl(st.fields[i]->getType(), elems[i],
                                prefix.withField(std::string(st.fields[i]->name)), out);
        }
        return;
    }

    if (canon.kind == slang::ast::SymbolKind::FixedSizeUnpackedArrayType) {
        const auto& arr = canon.as<slang::ast::FixedSizeUnpackedArrayType>();
        const auto range = arr.range;
        if (elems.size() != range.width())
            throw ConvertError("constant unpacked array element count mismatch");
        const int32_t step = range.isDescending() ? -1 : 1;
        int32_t idx = range.left;
        for (size_t i = 0; i < elems.size(); ++i, idx += step) {
            flattenConstantImpl(arr.elementType, elems[i], prefix.withIndex(idx), out);
        }
        return;
    }

    throw ConvertError("unsupported aggregate constant type");
}

} // namespace

std::vector<std::pair<AggregatePath, ir::ExprPtr>> TypeConverter::flattenConstant(
    const slang::ast::Type& ty, const slang::ConstantValue& cv) {
    std::vector<std::pair<AggregatePath, ir::ExprPtr>> out;
    flattenConstantImpl(ty, cv, {}, out);
    return out;
}

ir::ExprPtr TypeConverter::toBool(const ir::ExprPtr& e) {
    if (e->sort.isBV() && e->sort.width == 1)
        return e;
    if (e->sort.isReal())
        return ir::mkExpr(ir::Op::Ne, ir::Sort::boolean(), {e, ir::mkReal("0.0")});
    return ir::mkExpr(ir::Op::RedOr, ir::Sort::boolean(), {e});
}

ir::ExprPtr TypeConverter::coerceSort(const ir::ExprPtr& e, const ir::Sort& target) {
    if (e->sort == target)
        return e;
    if (target.isReal()) {
        if (e->sort.isReal())
            return e;
        return ir::mkExpr(ir::Op::IntToReal, ir::Sort::real(), {e});
    }
    // Target is BitVec.
    if (e->sort.isReal())
        return ir::mkExpr(ir::Op::RealToIntRound, target, {e});

    // Fuse narrowing conversion directly into $rtoi / real2int so Z3 never
    // constructs a wide 32-bit int2bv only to immediately truncate it.
    if ((e->op == ir::Op::RealToIntTrunc || e->op == ir::Op::RealToIntRound) &&
        target.width <= e->sort.width) {
        return ir::mkExpr(e->op, target, e->args);
    }

    // BV -> BV: sign-extend if source is signed and widening; else zero-extend/truncate.
    ir::Op op = (e->sort.isSigned && target.width > e->sort.width) ? ir::Op::SExt : ir::Op::ZExt;
    return ir::mkExpr(op, target, {e});
}

ir::ExprPtr TypeConverter::defaultZero(const ir::Sort& s) {
    return s.isReal() ? ir::mkReal("0.0") : ir::mkBV(0, s.width, s.isSigned);
}

ir::ExprPtr TypeConverter::replaceSlice(const ir::ExprPtr& base, uint32_t totalW, uint32_t hi,
                                        uint32_t lo, const ir::ExprPtr& rhs) {
    uint32_t sliceW = hi - lo + 1;
    ir::ExprPtr val = coerceSort(rhs, ir::Sort::bv(sliceW, false));
    if (lo == 0 && hi + 1 == totalW)
        return coerceSort(val, base->sort);

    std::vector<ir::ExprPtr> parts;
    auto pushFlattened = [&](const ir::ExprPtr& part) {
        if (part->op == ir::Op::Concat) {
            for (const auto& sub : part->args)
                parts.push_back(sub);
        } else {
            parts.push_back(part);
        }
    };
    if (hi + 1 < totalW)
        pushFlattened(ir::mkExtract(base, totalW - 1, hi + 1));
    pushFlattened(val);
    if (lo > 0)
        pushFlattened(ir::mkExtract(base, lo - 1, 0));

    return ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, base->sort.isSigned), std::move(parts));
}

} // namespace formalrnm::frontend
