// SPDX-License-Identifier: MIT
//
// Human-readable formatter for verification reports, vacuity reports, and traces.
#pragma once

#include "ir.hpp"
#include "report.hpp"

#include <string>

namespace formalrnm {

class ReportFormatter {
public:
    explicit ReportFormatter(const ir::TransitionSystem& ts, bool includeMonitors = false);

    std::string formatTrace(const Counterexample& cex) const;
    std::string formatReport(const CheckReport& report) const;
    std::string formatVacuityReport(const VacuityReport& report) const;

private:
    const ir::TransitionSystem& ts_;
    bool includeMonitors_;
};

/// Formats a counterexample or witness as an aligned cycle-by-cycle text table.
std::string formatTrace(const ir::TransitionSystem& ts, const Counterexample& cex,
                        bool includeMonitors = false);

/// Formats a complete verification report (warnings + status lines + traces)
/// consistently across CLI, Tcl, and Python interfaces.
std::string formatReport(const ir::TransitionSystem& ts, const CheckReport& report,
                         bool includeMonitors = false);

/// Formats a vacuity and assumption sanity report.
std::string formatVacuityReport(const ir::TransitionSystem& ts, const VacuityReport& report,
                                bool includeMonitors = false);

} // namespace formalrnm
