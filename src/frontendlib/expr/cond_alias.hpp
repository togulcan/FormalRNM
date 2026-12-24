// SPDX-License-Identifier: MIT
//
// Recognizes conditions that are equal because one is a pass-through copy of the other.
#pragma once

#include "transition_system.hpp"

namespace formalrnm::frontend {

/// Follows pure pass-through Wire aliases (e.g. child module input port `u_bit.en -> dac_en`)
/// so identical conditions across generated child instances merge into a single ITE.
ir::ExprPtr peelWireAlias(const ir::TransitionSystem& ts, ir::ExprPtr e);

bool sameCondViaAliases(const ir::TransitionSystem& ts, const ir::ExprPtr& a, const ir::ExprPtr& b);

} // namespace formalrnm::frontend
