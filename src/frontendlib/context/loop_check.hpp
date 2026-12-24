// SPDX-License-Identifier: MIT
//
// Detection of combinational loops while messages can still refer to the source.
#pragma once

#include "transition_system.hpp"

namespace formalrnm::frontend {

/// True if the wire's definition depends combinationally on its own value.
bool hasWireSelfLoop(const ir::TransitionSystem& ts, ir::SignalId id);

/// Throws ConvertError if a wire, or an initial value, depends on itself.
void rejectCombinationalLoops(const ir::TransitionSystem& ts);

} // namespace formalrnm::frontend
