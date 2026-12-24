// SPDX-License-Identifier: MIT
#include "report_formatter.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <vector>

namespace formalrnm {

ReportFormatter::ReportFormatter(const ir::TransitionSystem& ts, bool includeMonitors) :
    ts_(ts), includeMonitors_(includeMonitors) {}

std::string ReportFormatter::formatTrace(const Counterexample& cex) const {
    std::vector<ir::SignalId> cols;
    cols.reserve(ts_.signals.size());
    for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
        if (!includeMonitors_ && ts_.signals[id].isMonitor)
            continue;
        if (ts_.signals[id].clockEdge != ir::ClockEdge::None)
            continue; // every row is one clock edge; the clock has no value of its own
        cols.push_back(id);
    }

    std::vector<std::string> headers;
    headers.reserve(cols.size() + 1);
    headers.emplace_back(ts_.stepName());
    for (ir::SignalId id : cols)
        headers.push_back(ts_.signals[id].name);

    std::vector<std::vector<std::string>> rows;
    rows.reserve(cex.cycles.size());
    for (const auto& cyc : cex.cycles) {
        std::vector<std::string> r;
        r.reserve(cols.size() + 1);
        r.push_back(std::to_string(cyc.cycle));
        for (ir::SignalId id : cols) {
            if (id < cyc.values.size())
                r.push_back(cyc.values[id].str());
            else
                r.emplace_back("?");
        }
        rows.push_back(std::move(r));
    }

    std::vector<size_t> widths(headers.size(), 0);
    for (size_t c = 0; c < headers.size(); ++c) {
        widths[c] = headers[c].size();
        for (const auto& r : rows)
            widths[c] = std::max(widths[c], r[c].size());
    }

    std::ostringstream out;
    auto writeRow = [&](const std::vector<std::string>& cells) {
        for (size_t c = 0; c < cells.size(); ++c) {
            if (c > 0)
                out << " | ";
            out << std::left << std::setw(static_cast<int>(widths[c])) << cells[c];
        }
        out << '\n';
    };

    writeRow(headers);
    for (size_t c = 0; c < widths.size(); ++c) {
        if (c > 0)
            out << "-+-";
        out << std::string(widths[c], '-');
    }
    out << '\n';
    for (const auto& r : rows)
        writeRow(r);

    return out.str();
}

std::string ReportFormatter::formatReport(const CheckReport& report, bool showTrace) const {
    std::ostringstream out;
    for (const auto& w : report.warnings)
        out << "[WARN] " << w << '\n';

    for (const auto& res : report.results) {
        out << '[' << toString(res.status) << "] " << res.name;
        if (!res.location.empty())
            out << " (" << res.location << ')';
        if (res.status == CheckStatus::Proven && res.inductionK)
            out << " (k=" << *res.inductionK << ')';
        const bool hasTrace =
            (res.status == CheckStatus::Fail || res.status == CheckStatus::Covered) && res.cex;
        if (hasTrace)
            out << " at " << ts_.stepName() << ' ' << res.cex->failCycle;
        if (res.vacuous)
            out << " [VACUOUS]";
        if (!res.detail.empty())
            out << " — " << res.detail;
        out << '\n';

        if (hasTrace && showTrace)
            out << formatTrace(*res.cex) << '\n';
    }
    return out.str();
}

std::string ReportFormatter::formatVacuityReport(const VacuityReport& report) const {
    std::ostringstream out;
    for (const auto& w : report.warnings)
        out << "[WARN] " << w << '\n';

    if (!report.transitionRelationConsistent) {
        out << "[ERROR] Transition relation unsatisfiable at " << ts_.stepName() << ' '
            << report.trConflictCycle.value_or(0) << '\n';
    } else if (report.assumptionsConsistent) {
        out << "[OK] Assumptions consistent up to depth " << report.depth << '\n';
    } else {
        out << "[UNSAT] Assumptions conflict at " << ts_.stepName() << ' '
            << report.assumeConflictCycle.value_or(0) << '\n';
    }

    for (const auto& p : report.properties) {
        if (p.triggered) {
            out << "[NON-VACUOUS] " << p.name;
        } else if (p.triggerUnknown) {
            out << "[UNKNOWN] " << p.name;
        } else {
            out << "[VACUOUS] " << p.name;
        }
        if (!p.location.empty())
            out << " (" << p.location << ')';
        if (p.triggered && p.firstTriggerCycle)
            out << " — first triggered at " << ts_.stepName() << ' ' << *p.firstTriggerCycle;
        else if (p.triggerUnknown)
            out << " — trigger check inconclusive"
                << (p.detail.empty() ? "" : " (" + p.detail + ")");
        else
            out << " — precondition never triggered within depth " << report.depth;
        out << '\n';
    }
    return out.str();
}

std::string formatTrace(const ir::TransitionSystem& ts, const Counterexample& cex,
                        bool includeMonitors) {
    return ReportFormatter(ts, includeMonitors).formatTrace(cex);
}

std::string formatReport(const ir::TransitionSystem& ts, const CheckReport& report,
                         const ReportOptions& options) {
    return ReportFormatter(ts, options.includeMonitors).formatReport(report, options.showTrace);
}

std::string formatVacuityReport(const ir::TransitionSystem& ts, const VacuityReport& report,
                                bool includeMonitors) {
    return ReportFormatter(ts, includeMonitors).formatVacuityReport(report);
}

} // namespace formalrnm
