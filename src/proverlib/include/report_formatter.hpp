// SPDX-License-Identifier: MIT
//
// Human-readable formatter for verification reports and counterexample tables.
#pragma once

#include "ir.hpp"
#include "report.hpp"

#include <string>

namespace formalrnm {

class ReportFormatter {
public:
    explicit ReportFormatter(const ir::TransitionSystem& ts, bool includeMonitors = false);

    std::string formatTrace(const Counterexample& cex) const;
    std::string formatReport(const BmcReport& report) const;

private:
    const ir::TransitionSystem& ts_;
    bool includeMonitors_;
};

/// Formats a counterexample as an aligned cycle-by-cycle text table.
std::string formatTrace(const ir::TransitionSystem& ts, const Counterexample& cex,
                        bool includeMonitors = false);

/// Formats a complete verification report (status lines + counterexample traces)
/// consistently across CLI, Tcl, and Python interfaces.
std::string formatReport(const ir::TransitionSystem& ts, const BmcReport& report,
                         bool includeMonitors = false);

} // namespace formalrnm
