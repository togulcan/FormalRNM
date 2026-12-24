// SPDX-License-Identifier: MIT
//
// Common frame of all verification engines, and their factory.
#pragma once

#include "check_options.hpp"
#include "ir.hpp"
#include "report.hpp"

#include <memory>
#include <vector>

namespace formalrnm {

/// Selects the properties, checks the design itself for contradictions, lets the engine decide
/// the properties, and collects the warnings. An engine only implements `run`.
class ModelChecker {
public:
    virtual ~ModelChecker() = default;

    virtual Engine engineKind() const = 0;

    /// Checks all assertions and covers in `ts`, or those that `options.property` names.
    CheckReport check(const ir::TransitionSystem& ts, const CheckOptions& options) const;

    /// Instantiates the concrete verification engine for `engine`.
    static std::unique_ptr<ModelChecker> create(Engine engine);

protected:
    using Targets = std::vector<const ir::Property*>;

    /// Decides `targets` (at least one) up to `options.depth` (at least 1) and stores their
    /// results in `report.results`, in the same order. `report` holds the findings about the
    /// assumptions already, unless the engine checks them itself.
    virtual void run(const ir::TransitionSystem& ts, const Targets& targets,
                     const CheckOptions& options, CheckReport& report) const = 0;

    /// True if `run` looks for a conflict between the assumptions during its own search.
    virtual bool checksAssumptions(const ir::TransitionSystem& ts,
                                   const CheckOptions& options) const;
};

} // namespace formalrnm
