// SPDX-License-Identifier: MIT
//
// Dependency order of the combinational signals of a transition system.
#pragma once

#include "transition_system.hpp"

#include <vector>

namespace formalrnm::smt {

struct WireOrder {
    std::vector<ir::SignalId> acyclic; ///< Every wire comes after the wires that it reads.
    std::vector<ir::SignalId> cyclic;  ///< Wires on or behind a cycle (only in hand-written IR).
};

WireOrder computeWireOrder(const ir::TransitionSystem& ts);

} // namespace formalrnm::smt
