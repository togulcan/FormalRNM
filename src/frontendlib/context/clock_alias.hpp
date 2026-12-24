// SPDX-License-Identifier: MIT
//
// Signals that are the global clock under another name.
#pragma once

#include "transition_system.hpp"

namespace formalrnm::frontend {

/// Follows pure pass-through wires (e.g. child port `u_ch.clk -> clk`) to their source.
ir::SignalId resolveWireAlias(const ir::TransitionSystem& ts, ir::SignalId id);

/// Marks the aliases of the global clock in the simplified system `ts`. If the design reads the
/// clock as data, it warns and removes the mark instead.
void markClock(ir::TransitionSystem& ts);

} // namespace formalrnm::frontend
