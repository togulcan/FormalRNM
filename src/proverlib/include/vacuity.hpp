// SPDX-License-Identifier: MIT
//
// Vacuity checker: can the assertions of a design trigger at all?
#pragma once

#include "check_options.hpp"
#include "ir.hpp"
#include "report.hpp"

#include <vector>

namespace formalrnm {

class VacuityChecker {
public:
    explicit VacuityChecker(const ir::TransitionSystem& ts) : ts_(ts) {}

    /// Checks the design and its assumptions for contradictions, and then searches for the
    /// earliest cycle at which each assertion triggers, with a witness trace.
    VacuityReport check(const CheckOptions& options = {}) const;

private:
    using Targets = std::vector<const ir::Property*>;

    Targets selectAsserts(const CheckOptions& options) const;

    /// One pruned design and solver per assertion.
    void searchSeparately(const Targets& targets, const CheckOptions& options,
                          VacuityReport& report) const;
    /// One unrolling of the complete design, which also finds conflicts between assumptions.
    void searchShared(const Targets& targets, const CheckOptions& options,
                      VacuityReport& report) const;

    const ir::TransitionSystem& ts_;
};

} // namespace formalrnm
