// SPDX-License-Identifier: MIT
//
// The signals that stand for the variables and nets of the design.
#pragma once

#include "env.hpp"
#include "transition_system.hpp"

#include <optional>
#include <unordered_map>

namespace formalrnm::frontend {

class SymbolTable {
public:
    explicit SymbolTable(ir::TransitionSystem& ts) : ts_(ts) {}

    ir::SignalId add(EnvKey key, ir::Signal sig);

    /// Looks up a variable, following modport ports to the interface members they expose.
    std::optional<ir::SignalId> find(const EnvKey& key) const;
    std::optional<ir::SignalId> find(const slang::ast::Symbol* sym) const {
        return find(EnvKey{sym, {}});
    }

    /// The value of a variable: from `env` if it was assigned there, else the signal's.
    ir::ExprPtr read(const slang::ast::Symbol& sym, const Env& env,
                     const AggregatePath& path = {}) const;

private:
    ir::TransitionSystem& ts_;
    std::unordered_map<EnvKey, ir::SignalId, EnvKeyHash> signals_;
};

} // namespace formalrnm::frontend
