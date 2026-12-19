// SPDX-License-Identifier: MIT
#include "bmc.hpp"
#include "coi.hpp"
#include "z3_encoder.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm {

BmcReport check(const ir::TransitionSystem& ts, const BmcOptions& options) {
    if (options.engine == Engine::KInduction)
        return detail::runKInductionEngine(ts, options);

    BmcReport report;
    report.depth = options.depth;
    report.engine = Engine::Bmc;

    std::vector<std::string> targetNames;
    for (const auto* prop : ts.asserts()) {
        if (options.property && prop->name != *options.property)
            continue;
        targetNames.push_back(prop->name);
    }

    if (options.property && targetNames.empty())
        throw std::runtime_error("assertion property not found: '" + *options.property + "'");

    std::optional<CoiResult> coi;
    const ir::TransitionSystem* workTs = &ts;
    if (options.enableCoi && !targetNames.empty()) {
        coi = pruneConeOfInfluence(ts, targetNames);
        workTs = &coi->pruned;
    }

    std::vector<const ir::Property*> targets;
    for (const auto* prop : workTs->asserts()) {
        if (options.property && prop->name != *options.property)
            continue;
        targets.push_back(prop);
    }

    report.results.resize(targets.size());
    std::vector<size_t> active;
    active.reserve(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) {
        report.results[i].name = targets[i]->name;
        report.results[i].location = targets[i]->location;
        report.results[i].status = CheckStatus::Pass;
        active.push_back(i);
    }

    if (targets.empty() || options.depth == 0)
        return report;

    z3::context ctx;
    z3::solver solver(ctx);
    detail::Z3TsEncoder encoder(*workTs, ctx);

    for (uint32_t t = 0; t < options.depth && !active.empty(); ++t) {
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true);

        std::vector<size_t> stillActive;
        stillActive.reserve(active.size());

        for (size_t idx : active) {
            const auto* prop = targets[idx];
            z3::expr viol = encoder.encodePropertyViolation(t, *prop);
            encoder.flushAux(solver);

            solver.push();
            solver.add(viol);

            z3::check_result res = solver.check();
            if (res == z3::sat) {
                Counterexample rawCex = encoder.extractCounterexample(solver.get_model(), t);
                report.results[idx].status = CheckStatus::Fail;
                report.results[idx].cex =
                    coi ? detail::liftCounterexample(rawCex, ts, *coi) : std::move(rawCex);
            } else if (res == z3::unknown) {
                report.results[idx].status = CheckStatus::Unknown;
                report.results[idx].detail = solver.reason_unknown();
            } else {
                stillActive.push_back(idx);
            }

            solver.pop();
        }

        active = std::move(stillActive);
    }

    return report;
}

BmcReport proveKInduction(const ir::TransitionSystem& ts, const BmcOptions& options) {
    BmcOptions opts = options;
    opts.engine = Engine::KInduction;
    return check(ts, opts);
}

std::string formatTrace(const ir::TransitionSystem& ts, const Counterexample& cex,
                        bool includeMonitors) {
    std::vector<ir::SignalId> cols;
    cols.reserve(ts.signals.size());
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        if (!includeMonitors && ts.signals[id].isMonitor)
            continue;
        cols.push_back(id);
    }

    std::vector<std::string> headers;
    headers.reserve(cols.size() + 1);
    headers.emplace_back("cycle");
    for (ir::SignalId id : cols)
        headers.push_back(ts.signals[id].name);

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

std::string formatReport(const ir::TransitionSystem& ts, const BmcReport& report,
                         bool includeMonitors) {
    std::ostringstream out;
    for (const auto& res : report.results) {
        out << '[' << toString(res.status) << "] " << res.name;
        if (!res.location.empty())
            out << " (" << res.location << ')';
        if (res.status == CheckStatus::Proven && res.inductionK)
            out << " (k=" << *res.inductionK << ')';
        if (res.status == CheckStatus::Fail && res.cex)
            out << " at cycle " << res.cex->failCycle;
        if (!res.detail.empty())
            out << " — " << res.detail;
        out << '\n';

        if (res.status == CheckStatus::Fail && res.cex)
            out << formatTrace(ts, *res.cex, includeMonitors) << '\n';
    }
    return out.str();
}

} // namespace formalrnm
