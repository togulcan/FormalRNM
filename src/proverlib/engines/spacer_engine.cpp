// SPDX-License-Identifier: MIT
#include "spacer_engine.hpp"

#include "parallel.hpp"
#include "property_search.hpp"
#include "spacer_solver.hpp"
#include "unrolling_session.hpp"

#include <chrono>
#include <optional>
#include <string>
#include <utility>

namespace formalrnm {

namespace {

using namespace prover;

/// Searches for the trace of a violation that Spacer reported. The cycles before `fromCycle` must
/// be known to have none.
std::optional<Counterexample> findDeepTrace(const PropertyTarget& target, uint32_t fromCycle,
                                            const SolverLimits& limits) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(limits.timeoutMs);
    UnrollingSession session(target.ts(), limits, "d");
    for (uint32_t t = 0; std::chrono::steady_clock::now() < deadline; ++t) {
        session.step(t, /*constrainInit=*/true);
        const z3::expr goal = encodeGoal(session, target.property(), t);
        if (t < fromCycle) {
            session.addConstraint(!goal);
            continue;
        }
        GoalCheckResult chk = session.checkGoal(goal, t, /*extractTrace=*/true);
        if (chk.status == z3::sat)
            return target.lift(std::move(*chk.trace), limits.timeoutMs);
        if (chk.status == z3::unknown)
            break;
        session.addConstraint(!goal);
    }
    return std::nullopt;
}

/// Settles a result that BMC left open.
void decide(const ir::TransitionSystem& ts, const ir::Property& prop, const CheckOptions& options,
            PropertyResult& res) {
    const bool open = res.status == CheckStatus::Pass || res.status == CheckStatus::Unreachable ||
                      res.status == CheckStatus::Unknown;
    if (!open)
        return;

    SolverLimits limits = SolverLimits::of(options);
    if (limits.timeoutMs == 0)
        limits.timeoutMs = SpacerEngine::kDefaultTimeoutMs;
    const PropertyTarget target(ts, prop, options.enableCoi);
    const SpacerResult spacer = runSpacer(target.ts(), target.property(), limits);

    // Keeps a vacuity remark from BMC, which stays valid for a proven assertion.
    auto note = [&](const std::string& msg) {
        const bool keep = res.vacuous || res.vacuityUnknown;
        res.detail = keep && !res.detail.empty() ? res.detail + "; " + msg : msg;
    };

    switch (spacer.outcome) {
        case SpacerOutcome::Safe:
            res.status = res.isCover() ? CheckStatus::Unreachable : CheckStatus::Proven;
            note(res.isCover() ? "unreachable at any depth (inductive invariant)"
                               : "inductive invariant");
            return;
        case SpacerOutcome::Reachable: {
            // BMC has excluded the cycles below `depth`, unless it gave up.
            const uint32_t from = res.status == CheckStatus::Unknown ? 0 : options.depth;
            if (auto cex = findDeepTrace(target, from, limits)) {
                res.status = res.isCover() ? CheckStatus::Covered : CheckStatus::Fail;
                res.cex = std::move(cex);
                res.vacuous = false;
                res.vacuityUnknown = false;
                res.detail.clear();
                return;
            }
            const uint32_t depth = options.depth;
            res.status = CheckStatus::Unknown;
            note((res.isCover() ? "Spacer reports that the cover is reachable"
                                : "Spacer reports a violation") +
                 std::string(" beyond depth ") + std::to_string(depth) +
                 ", but no trace was found in time; increase the depth or timeout");
            return;
        }
        case SpacerOutcome::Inconclusive: {
            const std::string why = "Spacer inconclusive: " + spacer.reason;
            if (res.status == CheckStatus::Pass)
                note("bounded pass (" + why + ")");
            else
                res.detail += (res.detail.empty() ? "" : "; ") + why;
            return;
        }
    }
}

} // namespace

void SpacerEngine::run(const ir::TransitionSystem& ts, const Targets& targets,
                       const CheckOptions& options, CheckReport& report) const {
    BmcEngine::run(ts, targets, options, report);
    runParallel(targets.size(), options.jobs,
                [&](size_t i) { decide(ts, *targets[i], options, report.results[i]); });
}

} // namespace formalrnm
