// SPDX-License-Identifier: MIT
//
// Signal descriptors for FormalRNM's transition system IR.
#pragma once

#include "expr.hpp"
#include "sort.hpp"

#include <cstdint>
#include <string>

namespace formalrnm::ir {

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

/// The edge that separates two cycles, for signals that are the global clock.
enum class ClockEdge : uint8_t { None, Pos, Neg };

struct Signal {
    std::string name; ///< Hierarchical name relative to the top, e.g. "u_cmp.trip".
    Sort sort;
    SignalKind kind = SignalKind::Input;
    ExprPtr def;  ///< Wire definition.
    ExprPtr next; ///< State next-state function.
    ExprPtr init; ///< Optional State initial value (null = unconstrained).
    std::string location;
    bool isTopPort = false;
    bool isMonitor = false; ///< Synthesized during AST conversion (e.g. for `|=>`, $past).
    /// Set for the global clock of a single-clock design and its aliases, unless the design reads
    /// the clock as data. Each cycle ends with this edge, and the signal's value has no meaning.
    ClockEdge clockEdge = ClockEdge::None;

    /// Calls `fn` on each expression of the signal; expressions that are absent are skipped.
    template <typename Fn>
    void forEachExpr(Fn&& fn) {
        visitExprs(*this, fn);
    }
    template <typename Fn>
    void forEachExpr(Fn&& fn) const {
        visitExprs(*this, fn);
    }

private:
    template <typename Self, typename Fn>
    static void visitExprs(Self& self, Fn&& fn) {
        for (auto* e : {&self.def, &self.init, &self.next}) {
            if (*e)
                fn(*e);
        }
    }
};

} // namespace formalrnm::ir
