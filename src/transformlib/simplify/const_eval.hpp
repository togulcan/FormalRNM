// SPDX-License-Identifier: MIT
//
// Predicates and folding helpers for constant operands, shared by the simplifier's rule files.
#pragma once

#include "bit_ops.hpp"
#include "expr.hpp"
#include "rational.hpp"

#include <optional>

namespace formalrnm::ir {

inline bool isZeroBV(const ExprPtr& e) {
    return e->op == Op::ConstBV && bvIsZero(e->bits());
}

inline bool isOneBV(const ExprPtr& e) {
    return e->op == Op::ConstBV && bvIsOne(e->bits());
}

inline bool isAllOnesBV(const ExprPtr& e) {
    return e->op == Op::ConstBV && bvIsAllOnes(e->bits());
}

inline bool areConstBV(const ExprPtr& l, const ExprPtr& r) {
    return l->op == Op::ConstBV && r->op == Op::ConstBV;
}

/// The value of a real constant, unless it is too large for exact 64-bit arithmetic.
inline std::optional<SmallRat> constRat(const ExprPtr& e) {
    return e->op == Op::ConstReal ? parseSmallReal(e->text()) : std::nullopt;
}

inline bool isZeroReal(const ExprPtr& e) {
    const auto r = constRat(e);
    return r && r->num == 0;
}

inline bool isOneReal(const ExprPtr& e) {
    const auto r = constRat(e);
    return r && r->num == 1 && r->den == 1;
}

} // namespace formalrnm::ir
