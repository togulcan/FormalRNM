// SPDX-License-Identifier: MIT
#include "trigger_tracker.hpp"

#include <utility>

namespace formalrnm::prover {

void TriggerTracker::check(UnrollingSession& session, const ir::Property& prop, uint32_t t) {
    if (triggered_)
        return;
    const z3::expr trigger = session.encoder().encodePropertyTrigger(t, prop);
    GoalCheckResult found = session.checkGoal(trigger, t, /*extractTrace=*/false);
    if (found.status == z3::sat) {
        triggered_ = true;
    } else if (found.status == z3::unknown) {
        unknown_ = true;
        unknownReason_ = std::move(found.unknownReason);
    }
}

void TriggerTracker::reportTo(PropertyResult& res, const std::string& whyVacuous) const {
    if (triggered_)
        return;
    std::string msg = whyVacuous;
    if (unknown_) {
        res.vacuityUnknown = true;
        msg = "vacuity trigger check returned unknown";
        if (!unknownReason_.empty())
            msg += " (" + unknownReason_ + ")";
    } else {
        res.vacuous = true;
    }
    res.detail += (res.detail.empty() ? "" : "; ") + msg;
}

} // namespace formalrnm::prover
