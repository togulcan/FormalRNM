// SPDX-License-Identifier: MIT
//
// IR expressions, operators, and builder helpers.
#pragma once

#include "sort.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace formalrnm::ir {

using SignalId = uint32_t;

enum class Op : uint8_t {
    // Leaves
    ConstBV,   ///< `bits()` holds the value, LSB first.
    ConstReal, ///< `text()` holds an exact decimal or rational ("2.52", "1/3").
    Var,       ///< Reference to signal `var()` in the current cycle.

    // Unary
    BitNot,
    Neg,
    LogNot, ///< 1-bit result.
    RedAnd, ///< 1-bit result.
    RedOr,  ///< 1-bit result.
    RedXor, ///< 1-bit result.

    // Binary arithmetic / bitwise (same sort in, same sort out)
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    BitAnd,
    BitOr,
    BitXor,
    Shl,
    LShr,
    AShr,

    // Comparisons (operands share a sort; 1-bit result). Signedness for
    // bit-vectors comes from the operand sort.
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,

    // Logical (operands are 1-bit; 1-bit result)
    LogAnd,
    LogOr,

    // Structural
    Ite,     ///< args = {cond(1-bit), then, else}
    Concat,  ///< args MSB first
    Extract, ///< bits [hi():lo()] of args[0]
    ZExt,    ///< zero-extend / truncate to `sort.width`
    SExt,    ///< sign-extend / truncate to `sort.width`

    // Domain bridges (the heart of mixed-signal)
    IntToReal,      ///< $itor / implicit int->real (signedness from operand)
    RealToIntRound, ///< implicit real->int: round half away from zero
    RealToIntTrunc, ///< $rtoi: truncate toward zero
};

struct SliceRange {
    uint32_t hi = 0;
    uint32_t lo = 0;
    bool operator==(const SliceRange&) const = default;
};

struct Expr;
using ExprPtr = std::shared_ptr<const Expr>;

struct Expr {
    using Payload =
        std::variant<std::monostate, std::vector<bool>, std::string, SignalId, SliceRange>;

    Op op;
    Sort sort;
    std::vector<ExprPtr> args;
    Payload payload;

    bool isConst() const { return op == Op::ConstBV || op == Op::ConstReal; }

    const std::vector<bool>& bits() const { return std::get<std::vector<bool>>(payload); }
    const std::string& text() const { return std::get<std::string>(payload); }
    SignalId var() const { return std::get<SignalId>(payload); }
    SliceRange slice() const { return std::get<SliceRange>(payload); }
    uint32_t hi() const { return std::get<SliceRange>(payload).hi; }
    uint32_t lo() const { return std::get<SliceRange>(payload).lo; }

    /// For 1-bit ConstBV: returns its truth value.
    std::optional<bool> constBool() const {
        if (op == Op::ConstBV) {
            const auto& b = bits();
            if (b.size() == 1)
                return b[0];
        }
        return std::nullopt;
    }
};

// --- Builders -------------------------------------------------------------
//
// The builders fold constants and remove obviously redundant structure, so that the frontend can
// compose expressions freely. Thorough simplification is the job of `transformlib`.

ExprPtr mkExpr(Op op, Sort sort, std::vector<ExprPtr> args = {});
/// A copy of `e` with other operands.
ExprPtr mkWithArgs(const Expr& e, std::vector<ExprPtr> args);

ExprPtr mkBV(std::vector<bool> bitsLsbFirst, bool isSigned = false);
ExprPtr mkBV(uint64_t value, uint32_t width, bool isSigned = false);
ExprPtr mkTrue();
ExprPtr mkFalse();
ExprPtr mkReal(std::string text);
ExprPtr mkVar(SignalId id, Sort sort);

/// Bits [hi:lo] of `a`, looking through nested extracts and concatenations.
ExprPtr mkExtract(ExprPtr a, uint32_t hi, uint32_t lo);

ExprPtr mkNot(ExprPtr a);
ExprPtr mkAnd(ExprPtr a, ExprPtr b);
ExprPtr mkOr(ExprPtr a, ExprPtr b);
ExprPtr mkImplies(ExprPtr a, ExprPtr b);
ExprPtr mkIte(ExprPtr c, ExprPtr t, ExprPtr f);

/// True if two conditions are the same signal, slice, or negation of one. Other conditions only
/// compare equal if they are the same node, which keeps the check cheap.
bool exprSameCond(const ExprPtr& a, const ExprPtr& b);
/// True for a one-bit signal or a one-bit slice of a signal.
bool isCondAtom(const ExprPtr& e);

} // namespace formalrnm::ir
