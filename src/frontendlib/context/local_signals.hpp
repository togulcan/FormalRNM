// SPDX-License-Identifier: MIT
//
// Signals that exist only because of how code was converted, such as local variables and
// placeholders for unknown values. They are dropped if nothing depends on them.
#pragma once

#include "transition_system.hpp"

#include <string>
#include <utility>
#include <vector>

namespace formalrnm::frontend {

class LocalSignals {
public:
    /// `warning` is issued if the signal turns out to matter; it may be empty.
    void add(ir::SignalId id, std::string warning) { locals_.push_back({id, std::move(warning)}); }

    /// Removes the signals that nothing depends on from `ts` and warns about the others.
    void prune(ir::TransitionSystem& ts) const;

private:
    struct Local {
        ir::SignalId id = 0;
        std::string warning;
    };

    std::vector<Local> locals_;
};

} // namespace formalrnm::frontend
