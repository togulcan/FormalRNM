// SPDX-License-Identifier: MIT
//
// Dependency order of the combinational signals of a transition system.
#pragma once

#include "definition_order.hpp"
#include "transition_system.hpp"

namespace formalrnm::smt {

using WireOrder = ir::DefinitionOrder;

WireOrder computeWireOrder(const ir::TransitionSystem& ts);

} // namespace formalrnm::smt
