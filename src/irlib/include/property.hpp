// SPDX-License-Identifier: MIT
//
// Formal property descriptors (assertions and assumptions) for the IR.
#pragma once

#include "expr.hpp"

#include <cstdint>
#include <string>

namespace formalrnm::ir {

struct Property {
    enum class Kind : uint8_t { Assert, Assume };

    Kind kind = Kind::Assert;
    std::string name;
    ExprPtr cond;   ///< Must hold (1-bit).
    ExprPtr enable; ///< Property only checked/applied when enable holds (1-bit).
    std::string location;
    bool concurrent = false;
};

} // namespace formalrnm::ir
