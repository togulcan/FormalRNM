// SPDX-License-Identifier: MIT
//
// Conversions between bit-vectors and reals, expressed over mathematical integers.
#pragma once

#include "expr.hpp"
#include "z3_ops.hpp"

#include <z3++.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

namespace formalrnm::prover {

/// How to state that a bit-vector has the low bits of an integer.
enum class LowBits : uint8_t {
    Linear, ///< By linear equations, for a search with the incremental solver.
    Direct, ///< By Z3's own conversion, for a solver that only evaluates known values.
};

class RealIntBridge {
public:
    RealIntBridge(z3::context& ctx, AuxNames& aux, LowBits style) :
        ctx_(ctx), aux_(aux), style_(style) {}

    static z3::expr intToReal(const z3::expr& bv, bool isSigned);

    /// `op` is RealToIntTrunc or RealToIntRound. The result is a fresh symbol, which the pending
    /// constraints define. One integer serves all conversions of the same `r`, whatever width.
    z3::expr realToInt(ir::Op op, const z3::expr& r, uint32_t width);

    /// Moves the constraints of all conversions since the last call to `solver`.
    void flush(z3::solver& solver);

private:
    struct Key {
        ir::Op op;
        unsigned z3ArgId = 0;
        bool operator==(const Key&) const = default;
    };

    struct KeyHash {
        size_t operator()(const Key& k) const noexcept {
            const size_t h = std::hash<uint8_t>{}(static_cast<uint8_t>(k.op));
            return h ^ (std::hash<unsigned>{}(k.z3ArgId) + 0x9e3779b97f4a7c15ULL + (h << 6) +
                        (h >> 2));
        }
    };

    struct Conversion {
        z3::expr arg; ///< Keeps the term alive: Z3 may give the id of a dead term to a new one.
        z3::expr integer;
        uint32_t widestWidth = 0;
        std::optional<z3::expr> widestBv;
    };

    /// A new integer symbol equal to `r` rounded as `op` says.
    z3::expr roundedInt(ir::Op op, const z3::expr& r);
    /// The low `width` bits of the integer `k`.
    z3::expr lowBits(const z3::expr& k, uint32_t width);

    z3::context& ctx_;
    AuxNames& aux_;
    LowBits style_;
    std::unordered_map<Key, Conversion, KeyHash> conversions_;
    std::vector<z3::expr> pending_;
};

} // namespace formalrnm::prover
