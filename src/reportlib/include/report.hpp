// SPDX-License-Identifier: MIT
//
// Results of verification runs and vacuity checks.
#pragma once

#include "engine.hpp"
#include "property.hpp"
#include "trace.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace formalrnm {

enum class CheckStatus : uint8_t {
    Pass,        ///< Bounded assert: UNSAT up to `depth` (no counterexample within bound).
    Proven,      ///< Unbounded assert: proven for ALL cycles (0..infinity) by an unbounded engine.
    Fail,        ///< Assert SAT: counterexample found at `failCycle`.
    Covered,     ///< Cover SAT: witness trace found at `failCycle`.
    Unreachable, ///< Cover UNSAT: never reached within `depth`.
    Unknown,     ///< Solver returned unknown (e.g. timeout or nonlinear real arithmetic).
};

const char* toString(CheckStatus s);

struct PropertyResult {
    ir::Property::Kind kind = ir::Property::Kind::Assert;
    std::string name;
    std::string location;
    CheckStatus status = CheckStatus::Unknown;
    std::optional<Counterexample> cex; ///< Counterexample (Fail) or witness (Covered).
    std::optional<uint32_t> inductionK; ///< Induction depth k when status == Proven.
    bool vacuous = false;               ///< True when an assertion's trigger was never reachable.
    bool vacuityUnknown = false;        ///< True when Z3 returned unknown during trigger check.
    std::string detail;

    bool isCover() const { return kind == ir::Property::Kind::Cover; }
    bool covered() const { return status == CheckStatus::Covered; }
    bool passed() const {
        return status == CheckStatus::Pass || status == CheckStatus::Proven ||
               status == CheckStatus::Covered;
    }
    bool proven() const { return status == CheckStatus::Proven; }
};

/// What every run finds out about the design itself before it looks at a property.
struct ConsistencyReport {
    uint32_t depth = 0;
    bool transitionRelationConsistent = true;
    std::optional<uint32_t> trConflictCycle;
    bool assumptionsConsistent = true;
    std::optional<uint32_t> assumeConflictCycle;
    std::vector<std::string> warnings;
};

struct CheckReport : ConsistencyReport {
    Engine engine = Engine::Bmc;
    bool strictVacuity = false;
    std::vector<PropertyResult> results;

    bool hasVacuousProperties() const;
    bool hasUnknown() const;
    bool allPassed() const;

    /// True if every assertion is proven for all cycles and every cover was reached.
    bool allProven() const;

private:
    /// True if the run fails whatever the results of the properties are.
    bool failsAsAWhole() const;
};

struct PropertyVacuity {
    std::string name;
    std::string location;
    bool triggered = false;
    bool triggerUnknown = false;
    std::optional<uint32_t> firstTriggerCycle;
    std::optional<Counterexample> witness;
    std::string detail;
};

struct VacuityReport : ConsistencyReport {
    std::vector<PropertyVacuity> properties;

    bool hasVacuousProperties() const;
    bool hasUnknownVacuity() const;
    bool ok() const;
};

} // namespace formalrnm
