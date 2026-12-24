// SPDX-License-Identifier: MIT
//
// Dependency order of signals that are defined by expressions.
#pragma once

#include "expr.hpp"

#include <vector>

namespace formalrnm::ir {

struct DefinitionOrder {
    std::vector<SignalId> acyclic; ///< Every signal comes after the defined signals it reads.
    std::vector<SignalId> cyclic;  ///< Signals on or behind a cycle (only in hand-written IR).
};

/// `definitions[id]` is the definition of signal `id`, or null if the signal has none. Signals
/// without a definition are not part of the result.
DefinitionOrder orderDefinitions(const std::vector<ExprPtr>& definitions);

} // namespace formalrnm::ir
