// SPDX-License-Identifier: MIT
//
// FormalRNM intermediate representation: a flat, mixed-domain, synchronous
// transition system.
//
//   * Every value is either a fixed-width bit-vector (digital RTL, 2-state) or
//     a mathematical real (analog RNM signal). There are no floats: `real`
//     constants are kept as exact decimal/rational strings.
//   * Signals are Inputs (free every cycle), State (registers, with `next`
//     and optional `init`), or Wires (combinational definitions).
//   * Properties are evaluated each cycle on the current state + inputs,
//     matching the "sampled value" semantics of concurrent assertions.
//
// The IR is deliberately independent of slang and Z3 so the encoder and
// frontend can evolve separately.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace formalrnm::ir {

// ---------------------------------------------------------------------------
// Sorts
// ---------------------------------------------------------------------------

struct Sort {
    enum class Kind : uint8_t { BitVec, Real };

    Kind kind = Kind::BitVec;
    uint32_t width = 1; ///< Bit-vector width (unused for Real).
    bool isSigned = false;

    static Sort bv(uint32_t w, bool s = false) { return {Kind::BitVec, w, s}; }
    static Sort boolean() { return bv(1); }
    static Sort real() { return {Kind::Real, 0, true}; }

    bool isReal() const { return kind == Kind::Real; }
    bool isBV() const { return kind == Kind::BitVec; }

    bool operator==(const Sort& o) const {
        return kind == o.kind && (isReal() || (width == o.width && isSigned == o.isSigned));
    }

    std::string str() const {
        if (isReal())
            return "real";
        return std::string(isSigned ? "sbv" : "bv") + std::to_string(width);
    }
};

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

using SignalId = uint32_t;

enum class Op : uint8_t {
    // Leaves
    ConstBV,   ///< `bits` holds the value, LSB first.
    ConstReal, ///< `text` holds an exact decimal or rational ("2.52", "1/3").
    Var,       ///< Reference to signal `var` in the current cycle.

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
    Extract, ///< bits [hi:lo] of args[0]
    ZExt,    ///< zero-extend / truncate to `sort.width`
    SExt,    ///< sign-extend / truncate to `sort.width`

    // Domain bridges (the heart of mixed-signal)
    IntToReal,      ///< $itor / implicit int->real (signedness from operand)
    RealToIntRound, ///< implicit real->int: round half away from zero
    RealToIntTrunc, ///< $rtoi: truncate toward zero
};

struct Expr;
using ExprPtr = std::shared_ptr<const Expr>;

struct Expr {
    Op op;
    Sort sort;
    std::vector<ExprPtr> args;
    SignalId var = 0;
    std::vector<bool> bits; ///< ConstBV payload (LSB first).
    std::string text;       ///< ConstReal payload.
    uint32_t hi = 0, lo = 0;

    bool isConst() const { return op == Op::ConstBV || op == Op::ConstReal; }

    /// For 1-bit ConstBV: returns its truth value.
    std::optional<bool> constBool() const {
        if (op == Op::ConstBV && bits.size() == 1)
            return bits[0];
        return std::nullopt;
    }
};

// --- Builders -------------------------------------------------------------

inline ExprPtr mkExpr(Op op, Sort sort, std::vector<ExprPtr> args = {}) {
    auto e = std::make_shared<Expr>();
    e->op = op;
    e->sort = sort;
    e->args = std::move(args);
    return e;
}

inline ExprPtr mkBV(std::vector<bool> bitsLsbFirst, bool isSigned = false) {
    auto e = std::make_shared<Expr>();
    e->op = Op::ConstBV;
    e->sort = Sort::bv(static_cast<uint32_t>(bitsLsbFirst.size()), isSigned);
    e->bits = std::move(bitsLsbFirst);
    return e;
}

inline ExprPtr mkBV(uint64_t value, uint32_t width, bool isSigned = false) {
    std::vector<bool> b(width);
    for (uint32_t i = 0; i < width; ++i)
        b[i] = i < 64 && ((value >> i) & 1u);
    return mkBV(std::move(b), isSigned);
}

inline ExprPtr mkTrue() { return mkBV(1, 1); }
inline ExprPtr mkFalse() { return mkBV(0, 1); }

inline ExprPtr mkReal(std::string text) {
    auto e = std::make_shared<Expr>();
    e->op = Op::ConstReal;
    e->sort = Sort::real();
    e->text = std::move(text);
    return e;
}

inline ExprPtr mkVar(SignalId id, Sort sort) {
    auto e = std::make_shared<Expr>();
    e->op = Op::Var;
    e->sort = sort;
    e->var = id;
    return e;
}

inline ExprPtr mkExtract(ExprPtr a, uint32_t hi, uint32_t lo) {
    auto e = std::make_shared<Expr>();
    e->op = Op::Extract;
    e->sort = Sort::bv(hi - lo + 1, false);
    e->args = {std::move(a)};
    e->hi = hi;
    e->lo = lo;
    return e;
}

inline ExprPtr mkNot(ExprPtr a) {
    if (auto c = a->constBool())
        return *c ? mkFalse() : mkTrue();
    return mkExpr(Op::LogNot, Sort::boolean(), {std::move(a)});
}

inline ExprPtr mkAnd(ExprPtr a, ExprPtr b) {
    if (auto c = a->constBool())
        return *c ? b : mkFalse();
    if (auto c = b->constBool())
        return *c ? a : mkFalse();
    return mkExpr(Op::LogAnd, Sort::boolean(), {std::move(a), std::move(b)});
}

inline ExprPtr mkOr(ExprPtr a, ExprPtr b) {
    if (auto c = a->constBool())
        return *c ? mkTrue() : b;
    if (auto c = b->constBool())
        return *c ? mkTrue() : a;
    return mkExpr(Op::LogOr, Sort::boolean(), {std::move(a), std::move(b)});
}

inline ExprPtr mkImplies(ExprPtr a, ExprPtr b) { return mkOr(mkNot(std::move(a)), std::move(b)); }

inline ExprPtr mkIte(ExprPtr c, ExprPtr t, ExprPtr f) {
    if (t == f)
        return t;
    if (auto k = c->constBool())
        return *k ? t : f;
    Sort s = t->sort;
    return mkExpr(Op::Ite, s, {std::move(c), std::move(t), std::move(f)});
}

// ---------------------------------------------------------------------------
// Transition system
// ---------------------------------------------------------------------------

enum class SignalKind : uint8_t {
    Input, ///< Unconstrained each cycle (top-level inputs, undriven nets).
    State, ///< Register: value at t+1 = next(t). init constrains t=0.
    Wire,  ///< Combinational: value at t = def(t).
};

inline const char* toString(SignalKind k) {
    switch (k) {
        case SignalKind::Input: return "input";
        case SignalKind::State: return "state";
        case SignalKind::Wire: return "wire";
    }
    return "?";
}

struct Signal {
    std::string name; ///< Hierarchical name relative to the top, e.g. "u_cmp.trip".
    Sort sort;
    SignalKind kind = SignalKind::Input;
    ExprPtr def;  ///< Wire definition.
    ExprPtr next; ///< State next-state function.
    ExprPtr init; ///< Optional State initial value (null = unconstrained).
    std::string location;
    bool isTopPort = false;
    bool isMonitor = false; ///< Synthesized by the lowering (e.g. for `|=>`, $past).
};

struct Property {
    enum class Kind : uint8_t { Assert, Assume };

    Kind kind = Kind::Assert;
    std::string name;
    ExprPtr cond;   ///< Must hold (1-bit).
    ExprPtr enable; ///< Property only checked/applied when enable holds (1-bit).
    std::string location;
    bool concurrent = false;
};

struct TransitionSystem {
    std::string top;
    std::vector<Signal> signals;
    std::vector<Property> properties;
    std::vector<std::string> warnings;

    SignalId addSignal(Signal s) {
        auto id = static_cast<SignalId>(signals.size());
        byName.emplace(s.name, id);
        signals.push_back(std::move(s));
        return id;
    }

    std::optional<SignalId> find(const std::string& name) const {
        if (auto it = byName.find(name); it != byName.end())
            return it->second;
        return std::nullopt;
    }

    ExprPtr ref(SignalId id) const { return mkVar(id, signals.at(id).sort); }

    std::vector<const Property*> asserts() const { return filter(Property::Kind::Assert); }
    std::vector<const Property*> assumes() const { return filter(Property::Kind::Assume); }

private:
    std::unordered_map<std::string, SignalId> byName;

    std::vector<const Property*> filter(Property::Kind k) const {
        std::vector<const Property*> out;
        for (auto& p : properties)
            if (p.kind == k)
                out.push_back(&p);
        return out;
    }
};

/// Pretty-prints an expression (for debugging and `--dump-ir`).
std::string toString(const TransitionSystem& ts, const ExprPtr& e);

/// Pretty-prints the whole transition system.
std::string dump(const TransitionSystem& ts);

} // namespace formalrnm::ir
