// SPDX-License-Identifier: MIT
#include "lower.hpp"
#include "frontend.hpp"

namespace formalrnm {

ir::TransitionSystem lower(Design& /*design*/) {
    throw LowerError("AST lowering is not yet implemented");
}

} // namespace formalrnm
