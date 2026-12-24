// SPDX-License-Identifier: MIT
//
// Chooses the SMT-LIB2 logic that covers everything a transition system uses.
#pragma once

#include "transition_system.hpp"

#include <string>

namespace formalrnm::smt {

/// The narrowest logic for `ts`: QF_BV, QF_LRA, QF_NRA, or ALL for mixed domains.
std::string detectLogic(const ir::TransitionSystem& ts, bool includeAssumes);

} // namespace formalrnm::smt
