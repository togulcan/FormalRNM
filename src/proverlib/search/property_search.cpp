// SPDX-License-Identifier: MIT
#include "property_search.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace formalrnm::prover {

PropertyResult initialResult(const ir::Property& prop) {
    PropertyResult res;
    res.kind = prop.kind;
    res.name = prop.name;
    res.location = prop.location;
    res.status = res.isCover() ? CheckStatus::Unreachable : CheckStatus::Pass;
    return res;
}

z3::expr encodeGoal(UnrollingSession& session, const ir::Property& prop, uint32_t t) {
    return prop.kind == ir::Property::Kind::Cover
               ? session.encoder().encodeCoverHit(t, prop)
               : session.encoder().encodePropertyViolation(t, prop);
}

PropertySearch::PropertySearch(const ir::TransitionSystem& origTs, const ir::Property& origProp,
                               const CheckOptions& options, bool enableCoi) :
    options_(options), target_(origTs, origProp, enableCoi), result_(initialResult(origProp)) {}

void PropertySearch::step(UnrollingSession& session, uint32_t t) {
    const ir::Property& prop = target_.property();
    const z3::expr goal = encodeGoal(session, prop, t);
    GoalCheckResult found = session.checkGoal(goal, t, /*extractTrace=*/true);
    switch (found.status) {
        case z3::sat:
            result_.status = result_.isCover() ? CheckStatus::Covered : CheckStatus::Fail;
            result_.cex = target_.lift(std::move(*found.trace), options_.timeoutMs);
            trigger_.markTriggered();
            decided_ = true;
            return;
        case z3::unknown:
            result_.status = CheckStatus::Unknown;
            result_.detail = std::move(found.unknownReason);
            decided_ = true;
            return;
        case z3::unsat:
            if (options_.checkVacuity && !result_.isCover())
                trigger_.check(session, prop, t);
            // This follows from the constraints so far, but the solver would have to find it again
            // for every later cycle. With products of signals, that takes exponentially longer.
            session.addConstraint(!goal);
            return;
    }
}

PropertyResult PropertySearch::finish(std::optional<uint32_t> assumeConflictCycle) {
    const std::string withinDepth = " within depth " + std::to_string(options_.depth);
    if (result_.status == CheckStatus::Unreachable) {
        result_.detail = "not reached" + withinDepth;
    } else if (options_.checkVacuity && !result_.isCover() && result_.passed()) {
        const std::string never = "precondition never triggered";
        trigger_.reportTo(result_,
                          assumeConflictCycle
                              ? never + " before assumptions became unsatisfiable at " +
                                    target_.ts().stepName() + " " +
                                    std::to_string(*assumeConflictCycle)
                              : never + withinDepth);
    }
    return std::move(result_);
}

PropertyResult searchProperty(const ir::TransitionSystem& ts, const ir::Property& prop,
                              const CheckOptions& options,
                              std::optional<uint32_t> assumeConflictCycle) {
    PropertySearch search(ts, prop, options, options.enableCoi);
    UnrollingSession session(search.target().ts(), SolverLimits::of(options),
                             search.result().isCover() ? "c" : "b");
    const uint32_t depth = session.effectiveDepth(
        std::min(options.depth, assumeConflictCycle.value_or(options.depth)));
    for (uint32_t t = 0; t < depth && !search.decided(); ++t) {
        session.step(t, /*constrainInit=*/true);
        search.step(session, t);
    }
    return search.finish(assumeConflictCycle);
}

} // namespace formalrnm::prover
