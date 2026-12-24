// SPDX-License-Identifier: MIT
#include "type_converter.hpp"

#include "convert.hpp"

#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/Type.h>
#include <slang/numeric/ConstantValue.h>
#include <slang/numeric/SVInt.h>

#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <vector>

namespace formalrnm::frontend {

std::string TypeConverter::doubleToExactRealText(double v) {
    if (!std::isfinite(v))
        throw ConvertError("non-finite floating-point constant is not supported");
    if (v == 0.0)
        return "0.0";

    char buf[64];
    // slang only provides the double nearest to a literal. A multiple of 2^-20 was almost certainly
    // written exactly, so keep all of its digits; anything else (such as 0.1) stands for the
    // shortest decimal that rounds to this double.
    if (std::abs(v) < 0x1p32 && std::trunc(v * 0x1p20) == v * 0x1p20) {
        auto [end, err] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, 20);
        if (err != std::errc{})
            throw ConvertError("failed to format floating-point constant");
        std::string exact(buf, end);
        exact.erase(exact.find_last_not_of('0') + 1);
        return exact.back() == '.' ? exact + "0" : exact;
    }
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v);
    if (ec != std::errc{})
        throw ConvertError("failed to format floating-point constant");

    std::string s(buf, ptr);
    // Expand scientific notation (e.g. "1.5e-05" or "-2e+06") to exact decimal.
    auto ePos = s.find_first_of("eE");
    if (ePos == std::string::npos)
        return s;

    bool neg = false;
    size_t start = 0;
    if (s[0] == '-') {
        neg = true;
        start = 1;
    } else if (s[0] == '+') {
        start = 1;
    }

    std::string mant = s.substr(start, ePos - start);
    int exp = std::stoi(s.substr(ePos + 1));

    auto dotPos = mant.find('.');
    int fracDigits = 0;
    std::string digits;
    if (dotPos != std::string::npos) {
        fracDigits = static_cast<int>(mant.size() - dotPos - 1);
        digits = mant.substr(0, dotPos) + mant.substr(dotPos + 1);
    } else {
        digits = mant;
    }

    int decPos = static_cast<int>(digits.size()) - fracDigits + exp;
    std::string out = neg ? "-" : "";
    if (decPos <= 0) {
        out += "0.";
        out.append(static_cast<size_t>(-decPos), '0');
        out += digits;
    } else if (decPos >= static_cast<int>(digits.size())) {
        out += digits;
        out.append(static_cast<size_t>(decPos - static_cast<int>(digits.size())), '0');
    } else {
        out += digits.substr(0, static_cast<size_t>(decPos));
        out.push_back('.');
        out += digits.substr(static_cast<size_t>(decPos));
    }
    return out;
}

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
        return ir::mkReal(doubleToExactRealText(static_cast<double>(cv.real())));
    if (cv.isShortReal())
        return ir::mkReal(doubleToExactRealText(static_cast<double>(cv.shortReal())));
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

uint64_t maskWidth(uint64_t v, uint32_t width) {
    if (width == 0)
        return 0;
    if (width >= 64)
        return v;
    return v & ((uint64_t{1} << width) - 1);
}

int64_t signExtend(uint64_t v, uint32_t width) {
    if (width == 0)
        return 0;
    if (width >= 64)
        return static_cast<int64_t>(v);
    uint64_t m = uint64_t{1} << (width - 1);
    uint64_t masked = maskWidth(v, width);
    return static_cast<int64_t>((masked ^ m) - m);
}

std::optional<uint64_t> evalConstBits(const ir::ExprPtr& e) {
    if (!e || !e->sort.isBV() || e->sort.width > 64)
        return std::nullopt;

    const uint32_t w = e->sort.width;
    switch (e->op) {
        case ir::Op::ConstBV: {
            const auto& b = e->bits();
            uint64_t v = 0;
            for (size_t i = 0; i < b.size() && i < 64; ++i) {
                if (b[i])
                    v |= (uint64_t{1} << i);
            }
            return maskWidth(v, w);
        }
        case ir::Op::BitNot: {
            auto a = evalConstBits(e->args[0]);
            return a ? std::optional<uint64_t>(maskWidth(~(*a), w)) : std::nullopt;
        }
        case ir::Op::Neg: {
            auto a = evalConstBits(e->args[0]);
            return a ? std::optional<uint64_t>(maskWidth(uint64_t{0} - *a, w)) : std::nullopt;
        }
        case ir::Op::LogNot: {
            auto a = evalConstBits(e->args[0]);
            return a ? std::optional<uint64_t>(*a == 0 ? 1 : 0) : std::nullopt;
        }
        case ir::Op::RedAnd: {
            auto a = evalConstBits(e->args[0]);
            if (!a)
                return std::nullopt;
            uint32_t aw = e->args[0]->sort.width;
            return maskWidth(*a, aw) == maskWidth(~uint64_t{0}, aw) ? 1 : 0;
        }
        case ir::Op::RedOr: {
            auto a = evalConstBits(e->args[0]);
            return a ? std::optional<uint64_t>(*a != 0 ? 1 : 0) : std::nullopt;
        }
        case ir::Op::RedXor: {
            auto a = evalConstBits(e->args[0]);
            if (!a)
                return std::nullopt;
            return std::popcount(*a) & 1u;
        }
        case ir::Op::Add: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            return (l && r) ? std::optional<uint64_t>(maskWidth(*l + *r, w)) : std::nullopt;
        }
        case ir::Op::Sub: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            return (l && r) ? std::optional<uint64_t>(maskWidth(*l - *r, w)) : std::nullopt;
        }
        case ir::Op::Mul: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            return (l && r) ? std::optional<uint64_t>(maskWidth(*l * *r, w)) : std::nullopt;
        }
        case ir::Op::Div: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            if (!l || !r || *r == 0)
                return std::nullopt;
            if (e->sort.isSigned) {
                int64_t sl = signExtend(*l, e->args[0]->sort.width);
                int64_t sr = signExtend(*r, e->args[1]->sort.width);
                if (sr == -1 && sl == std::numeric_limits<int64_t>::min())
                    return maskWidth(static_cast<uint64_t>(sl), w);
                return maskWidth(static_cast<uint64_t>(sl / sr), w);
            }
            return maskWidth(*l / *r, w);
        }
        case ir::Op::Mod: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            if (!l || !r || *r == 0)
                return std::nullopt;
            if (e->sort.isSigned) {
                int64_t sl = signExtend(*l, e->args[0]->sort.width);
                int64_t sr = signExtend(*r, e->args[1]->sort.width);
                if (sr == -1 && sl == std::numeric_limits<int64_t>::min())
                    return 0;
                return maskWidth(static_cast<uint64_t>(sl % sr), w);
            }
            return maskWidth(*l % *r, w);
        }
        case ir::Op::BitAnd: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            return (l && r) ? std::optional<uint64_t>(maskWidth(*l & *r, w)) : std::nullopt;
        }
        case ir::Op::BitOr: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            return (l && r) ? std::optional<uint64_t>(maskWidth(*l | *r, w)) : std::nullopt;
        }
        case ir::Op::BitXor: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            return (l && r) ? std::optional<uint64_t>(maskWidth(*l ^ *r, w)) : std::nullopt;
        }
        case ir::Op::Shl: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            if (!l || !r)
                return std::nullopt;
            if (*r >= w)
                return 0;
            return maskWidth(*l << *r, w);
        }
        case ir::Op::LShr: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            if (!l || !r)
                return std::nullopt;
            if (*r >= w)
                return 0;
            return maskWidth(*l >> *r, w);
        }
        case ir::Op::AShr: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            if (!l || !r)
                return std::nullopt;
            if (!e->args[0]->sort.isSigned) {
                if (*r >= w)
                    return 0;
                return maskWidth(*l >> *r, w);
            }
            int64_t sl = signExtend(*l, e->args[0]->sort.width);
            if (*r >= w)
                return maskWidth(sl < 0 ? ~uint64_t{0} : uint64_t{0}, w);
            return maskWidth(static_cast<uint64_t>(sl >> *r), w);
        }
        case ir::Op::Eq: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            return (l && r) ? std::optional<uint64_t>(*l == *r ? 1 : 0) : std::nullopt;
        }
        case ir::Op::Ne: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            return (l && r) ? std::optional<uint64_t>(*l != *r ? 1 : 0) : std::nullopt;
        }
        case ir::Op::Lt:
        case ir::Op::Le:
        case ir::Op::Gt:
        case ir::Op::Ge: {
            auto l = evalConstBits(e->args[0]);
            auto r = evalConstBits(e->args[1]);
            if (!l || !r)
                return std::nullopt;
            bool isSigned = e->args[0]->sort.isSigned && e->args[1]->sort.isSigned;
            bool res = false;
            if (isSigned) {
                int64_t sl = signExtend(*l, e->args[0]->sort.width);
                int64_t sr = signExtend(*r, e->args[1]->sort.width);
                if (e->op == ir::Op::Lt) res = sl < sr;
                else if (e->op == ir::Op::Le) res = sl <= sr;
                else if (e->op == ir::Op::Gt) res = sl > sr;
                else res = sl >= sr;
            } else {
                if (e->op == ir::Op::Lt) res = *l < *r;
                else if (e->op == ir::Op::Le) res = *l <= *r;
                else if (e->op == ir::Op::Gt) res = *l > *r;
                else res = *l >= *r;
            }
            return res ? 1 : 0;
        }
        case ir::Op::LogAnd: {
            auto l = evalConstBits(e->args[0]);
            if (l && *l == 0)
                return 0;
            auto r = evalConstBits(e->args[1]);
            return (l && r) ? std::optional<uint64_t>((*l != 0 && *r != 0) ? 1 : 0) : std::nullopt;
        }
        case ir::Op::LogOr: {
            auto l = evalConstBits(e->args[0]);
            if (l && *l != 0)
                return 1;
            auto r = evalConstBits(e->args[1]);
            return (l && r) ? std::optional<uint64_t>((*l != 0 || *r != 0) ? 1 : 0) : std::nullopt;
        }
        case ir::Op::Ite: {
            auto c = evalConstBits(e->args[0]);
            if (!c)
                return std::nullopt;
            return evalConstBits(*c != 0 ? e->args[1] : e->args[2]);
        }
        case ir::Op::ZExt: {
            auto a = evalConstBits(e->args[0]);
            return a ? std::optional<uint64_t>(maskWidth(*a, w)) : std::nullopt;
        }
        case ir::Op::SExt: {
            auto a = evalConstBits(e->args[0]);
            if (!a)
                return std::nullopt;
            return maskWidth(static_cast<uint64_t>(signExtend(*a, e->args[0]->sort.width)), w);
        }
        case ir::Op::Extract: {
            auto a = evalConstBits(e->args[0]);
            if (!a || e->lo() >= 64)
                return std::nullopt;
            return maskWidth(*a >> e->lo(), e->hi() - e->lo() + 1);
        }
        case ir::Op::Concat: {
            uint64_t res = 0;
            for (const auto& part : e->args) {
                auto pv = evalConstBits(part);
                if (!pv)
                    return std::nullopt;
                uint32_t pw = part->sort.width;
                if (pw >= 64)
                    res = *pv;
                else
                    res = (res << pw) | maskWidth(*pv, pw);
            }
            return maskWidth(res, w);
        }
        default:
            return std::nullopt;
    }
}

} // namespace

std::vector<TypeConverter::LeafSpec> TypeConverter::flattenLeaves(const slang::ast::Type& ty) {
    std::vector<LeafSpec> out;
    flattenLeavesImpl(ty, {}, out);
    return out;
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

std::optional<int64_t> TypeConverter::tryEvalConstInt(const ir::ExprPtr& e) {
    auto bits = evalConstBits(e);
    if (!bits)
        return std::nullopt;
    if (e->sort.isSigned)
        return signExtend(*bits, e->sort.width);
    return static_cast<int64_t>(*bits);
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
