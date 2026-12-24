// SPDX-License-Identifier: MIT
//
// Bit-accurate dependency analysis for wires that read themselves.
#pragma once

#include "signal.hpp"

namespace formalrnm::ir {

/// True if some bit of the wire `sig` depends on itself through the wire's own definition.
/// `assign y = {y[2:0], x}` is fine, `assign y = y + 1` is a loop. Anything that cannot be
/// analyzed (very wide signals, reals) counts as a loop.
bool hasBitLevelSelfLoop(const Signal& sig, SignalId selfId);

} // namespace formalrnm::ir
