// SPDX-License-Identifier: MIT
#include "formalrnm/bmc.hpp"

#include <stdexcept>

namespace formalrnm {

BmcReport check(const ir::TransitionSystem& /*ts*/, const BmcOptions& /*options*/) {
    throw std::logic_error("BMC engine is not yet implemented");
}

std::string formatTrace(const ir::TransitionSystem& /*ts*/, const Counterexample& /*cex*/,
                        bool /*includeMonitors*/) {
    throw std::logic_error("Trace formatting is not yet implemented");
}

} // namespace formalrnm
