// SPDX-License-Identifier: MIT
#include "type_converter.hpp"

#include "convert.hpp"

#include <slang/ast/types/Type.h>
#include <slang/numeric/ConstantValue.h>
#include <slang/numeric/SVInt.h>

#include <charconv>
#include <cmath>
#include <vector>

namespace formalrnm::frontend {

std::string TypeConverter::doubleToExactRealText(double v) {
    if (!std::isfinite(v))
        throw ConvertError("non-finite floating-point constant is not supported");
    if (v == 0.0)
        return "0.0";

    char buf[64];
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
    if (hi + 1 < totalW)
        parts.push_back(ir::mkExtract(base, totalW - 1, hi + 1));
    parts.push_back(val);
    if (lo > 0)
        parts.push_back(ir::mkExtract(base, lo - 1, 0));

    return ir::mkExpr(ir::Op::Concat, ir::Sort::bv(totalW, base->sort.isSigned), std::move(parts));
}

} // namespace formalrnm::frontend
