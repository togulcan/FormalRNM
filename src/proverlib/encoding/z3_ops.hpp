// SPDX-License-Identifier: MIT
//
// IR operators on Z3 terms. Nothing here knows about signals or cycles.
#pragma once

#include "expr.hpp"

#include <z3++.h>

#include <cstdint>
#include <string>
#include <utility>

namespace formalrnm::prover {

/// Numbers the auxiliary symbols of one encoder.
class AuxNames {
public:
    explicit AuxNames(std::string prefix) : prefix_(std::move(prefix)) {}

    /// A suffix that no earlier call returned.
    std::string next() { return prefix_ + "_" + std::to_string(counter_++); }

private:
    std::string prefix_;
    uint64_t counter_ = 0;
};

/// `e != 0` for bit-vectors and reals. Booleans stay as they are.
z3::expr toBool(const z3::expr& e);
z3::expr bv1FromBool(const z3::expr& b);

/// Truncates, or extends by the sign or by zeros.
z3::expr resizeBV(const z3::expr& a, uint32_t targetWidth, bool isSigned);

/// The value of a ConstBV or ConstReal expression.
z3::expr encodeConst(z3::context& ctx, const ir::Expr& e);

z3::expr encodeUnary(ir::Op op, const z3::expr& a);
z3::expr encodeBitwise(ir::Op op, const z3::expr& a, const z3::expr& b);

/// `signedOperand` tells whether `>>>` fills with the sign bit of `a`.
z3::expr encodeShift(ir::Op op, const z3::expr& a, const z3::expr& amount, bool signedOperand);

/// `isSigned` selects signed bit-vector comparison and is ignored for reals.
z3::expr encodeCompare(ir::Op op, const z3::expr& a, const z3::expr& b, bool isSigned);

/// Arithmetic of the expression `e` on its encoded operands. The result of a division by zero is
/// an arbitrary value: a fresh symbol named with `aux`.
z3::expr encodeArith(const ir::Expr& e, const z3::expr& a, const z3::expr& b, AuxNames& aux);

} // namespace formalrnm::prover
