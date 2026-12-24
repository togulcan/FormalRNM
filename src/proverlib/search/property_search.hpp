// SPDX-License-Identifier: MIT
// Bounded search for the violation of an assertion or the witness of a cover.
#pragma once

#include "check_options.hpp"
#include "property_target.hpp"
#include "report.hpp"
#include "trigger_tracker.hpp"
#include "unrolling_session.hpp"

#include <cstdint>
#include <optional>

namespace formalrnm::prover {

/// The result of a property before any cycle was searched.
PropertyResult initialResult(const ir::Property& prop);

/// The state that must be unreachable for a verdict without a trace: the violation of an
/// assertion, or the cover point itself.
z3::expr encodeGoal(UnrollingSession& session, const ir::Property& prop, uint32_t t);

/// Searches one property cycle by cycle. The caller owns the session, so that several searches
/// can share one.
class PropertySearch {
public:
    PropertySearch(const ir::TransitionSystem& origTs, const ir::Property& origProp,
                   const CheckOptions& options, bool enableCoi);

    const PropertyTarget& target() const { return target_; }
    TriggerTracker& trigger() { return trigger_; }
    PropertyResult& result() { return result_; }

    /// True once a trace was found or the solver gave up.
    bool decided() const { return decided_; }

    /// Searches cycle `t`, which `session` (a session of `target().ts()`) has just unrolled.
    void step(UnrollingSession& session, uint32_t t);

    /// Completes and returns the result after the last cycle. `assumeConflictCycle` is the cycle
    /// at which the search had to stop because the assumptions exclude every later one.
    PropertyResult finish(std::optional<uint32_t> assumeConflictCycle = std::nullopt);

private:
    const CheckOptions& options_;
    PropertyTarget target_;
    PropertyResult result_;
    TriggerTracker trigger_;
    bool decided_ = false;
};

/// Runs a complete search in a session of its own, up to `CheckOptions::depth` or the cycle at
/// which the assumptions become unsatisfiable.
PropertyResult searchProperty(const ir::TransitionSystem& ts, const ir::Property& prop,
                              const CheckOptions& options,
                              std::optional<uint32_t> assumeConflictCycle);

} // namespace formalrnm::prover
