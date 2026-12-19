// SPDX-License-Identifier: MIT
//
// VCD (Value Change Dump) writer for mixed-signal counterexample traces.
#pragma once

#include "formalrnm/bmc.hpp"
#include "formalrnm/ir.hpp"

#include <ostream>
#include <string>

namespace formalrnm {

/// Writes a counterexample trace in IEEE 1364 VCD format (`reg` for BitVec, `real` for Real).
void writeVcd(std::ostream& os, const ir::TransitionSystem& ts, const Counterexample& cex,
              bool includeMonitors = false);

/// Convenience overload writing directly to a file path. Throws on I/O error.
void writeVcdFile(const std::string& path, const ir::TransitionSystem& ts,
                  const Counterexample& cex, bool includeMonitors = false);

} // namespace formalrnm
