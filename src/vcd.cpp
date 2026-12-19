// SPDX-License-Identifier: MIT
#include "formalrnm/vcd.hpp"

#include <stdexcept>

namespace formalrnm {

void writeVcd(std::ostream& /*os*/, const ir::TransitionSystem& /*ts*/,
              const Counterexample& /*cex*/, bool /*includeMonitors*/) {
    throw std::logic_error("VCD writer is not yet implemented");
}

void writeVcdFile(const std::string& /*path*/, const ir::TransitionSystem& /*ts*/,
                  const Counterexample& /*cex*/, bool /*includeMonitors*/) {
    throw std::logic_error("VCD writer is not yet implemented");
}

} // namespace formalrnm
