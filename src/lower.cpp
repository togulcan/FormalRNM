// SPDX-License-Identifier: MIT
#include "formalrnm/lower.hpp"
#include "formalrnm/frontend.hpp"

namespace formalrnm {

ir::TransitionSystem lower(Design& /*design*/) {
    throw LowerError("AST lowering is not yet implemented");
}

} // namespace formalrnm
