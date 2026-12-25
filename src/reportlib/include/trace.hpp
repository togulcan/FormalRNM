// SPDX-License-Identifier: MIT
//
// Counterexample and witness traces with typed signal values.
#pragma once

#include "sort.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace formalrnm {

/// Concrete typed signal value extracted from a Z3 counterexample model.
/// Keeps exact bit-strings for BitVec and exact rational/decimal + double
/// approximation for Real so VCD writers and Python bindings never need to
/// re-parse formatted text.
struct TraceValue {
    ir::Sort::Kind kind = ir::Sort::Kind::BitVec;
    bool unknown = false; ///< True when signal could not be reconstructed (rendered as '?' / 'x').
    std::string bits;     ///< MSB-first binary digits for BitVec (e.g. "1010", or "xxxx").
    /// Exact Z3 rational or decimal text for Real (e.g. "121/50", "?"). An irrational number is a
    /// root of a polynomial: "(root-obj (+ (^ x 2) (- 2)) 2)" is the second real root of x^2 - 2.
    std::string rational;
    double approx = 0.0;  ///< Floating-point approximation for Real (NaN when unknown).

    static TraceValue bv(std::string msbFirstBits) {
        TraceValue v;
        v.kind = ir::Sort::Kind::BitVec;
        v.bits = std::move(msbFirstBits);
        return v;
    }

    static TraceValue real(std::string exactText, double approxVal) {
        TraceValue v;
        v.kind = ir::Sort::Kind::Real;
        v.rational = std::move(exactText);
        v.approx = approxVal;
        return v;
    }

    static TraceValue unknownBV(uint32_t width) {
        TraceValue v;
        v.kind = ir::Sort::Kind::BitVec;
        v.unknown = true;
        v.bits.assign(width, 'x');
        return v;
    }

    static TraceValue unknownReal() {
        TraceValue v;
        v.kind = ir::Sort::Kind::Real;
        v.unknown = true;
        v.rational = "?";
        v.approx = std::numeric_limits<double>::quiet_NaN();
        return v;
    }

    bool isReal() const { return kind == ir::Sort::Kind::Real; }
    bool isBV() const { return kind == ir::Sort::Kind::BitVec; }
    bool isUnknown() const { return unknown; }
    bool isIrrational() const { return isReal() && rational.starts_with("(root-obj"); }

    /// Human-readable representation: "4'b1010", "2.42", "1/3 (~0.333333)",
    /// "~1.41421 (irrational)", or "?" when unknown.
    /// Reals are never rounded silently: those without a short exact decimal keep the fraction.
    std::string str() const;

    /// Parses bit-vector value into uint64_t (returns nullopt for Real, unknown, or width > 64).
    std::optional<uint64_t> asUint64() const {
        if (unknown || !isBV() || bits.empty() || bits.size() > 64)
            return std::nullopt;
        uint64_t out = 0;
        for (char c : bits) {
            if (c != '0' && c != '1')
                return std::nullopt;
            out = (out << 1) | static_cast<uint64_t>(c - '0');
        }
        return out;
    }
};

/// Signal values for a single cycle in a counterexample or witness trace.
struct TraceCycle {
    uint32_t cycle = 0;
    /// Indexed by `ir::SignalId`.
    std::vector<TraceValue> values;
};

/// What a trace does when it is replayed with 64-bit floating-point numbers, as in a simulator.
enum class FloatReplay : uint8_t {
    NotRun,        ///< The design has no reals, or a value that matters is unknown.
    Reproduced,    ///< The assertion fails, or the cover is reached, in some cycle of the trace.
    NotReproduced, ///< It does not, because of rounding. Other traces still may.
};

struct Counterexample {
    uint32_t failCycle = 0;
    std::vector<TraceCycle> cycles;
    /// True if the values of signals outside the cone of influence could not be reconstructed.
    bool hasUnknownSignals = false;
    std::string warning; ///< Diagnostic explaining why pruned signals are marked '?'.
    FloatReplay floatReplay = FloatReplay::NotRun; ///< Filled in by `Session::prove`.
};

} // namespace formalrnm
