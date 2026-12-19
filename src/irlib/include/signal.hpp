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
};

} // namespace formalrnm::ir
