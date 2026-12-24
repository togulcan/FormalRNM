// SPDX-License-Identifier: MIT
//
// Removal of signals that nothing refers to any more.
#pragma once

#include "transition_system.hpp"

#include <vector>

namespace formalrnm::ir {

/// Removes every signal with `keep[id] == false` and renumbers the others in order. Nothing that
/// is kept may refer to a removed signal.
void keepSignals(TransitionSystem& ts, const std::vector<bool>& keep);

} // namespace formalrnm::ir
