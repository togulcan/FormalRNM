// SPDX-License-Identifier: MIT
//
// Formal property descriptors (assertions, assumptions, and covers) for the IR.
#pragma once

#include "expr.hpp"

#include <cstdint>
#include <string>

namespace formalrnm::ir {

struct Property {
    enum class Kind : uint8_t { Assert, Assume, Cover };

    Kind kind = Kind::Assert;
    std::string name;
    ExprPtr cond;       ///< Must hold for Assert/Assume, or be hit for Cover (1-bit).
    ExprPtr enable;     ///< Property only checked/applied when enable holds (1-bit).
    ExprPtr antecedent; ///< Optional trigger antecedent from top-level `|->` / `->` (1-bit).
    std::string location;
    bool concurrent = false;
};

inline const char* toString(Property::Kind k) {
    switch (k) {
        case Property::Kind::Assert: return "assert";
        case Property::Kind::Assume: return "assume";
        case Property::Kind::Cover: return "cover";
    }
    return "?";
}

} // namespace formalrnm::ir
