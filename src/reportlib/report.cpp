// SPDX-License-Identifier: MIT
#include "report.hpp"

#include <algorithm>

namespace formalrnm {

const char* toString(CheckStatus s) {
    switch (s) {
        case CheckStatus::Pass: return "PASS";
        case CheckStatus::Proven: return "PROVEN";
        case CheckStatus::Fail: return "FAIL";
        case CheckStatus::Covered: return "COVERED";
        case CheckStatus::Unreachable: return "UNREACHABLE";
        case CheckStatus::Unknown: return "UNKNOWN";
    }
    return "?";
}

bool CheckReport::hasVacuousProperties() const {
    return std::ranges::any_of(results,
                               [](const auto& r) { return !r.isCover() && r.vacuous; });
}

bool CheckReport::hasUnknown() const {
    return std::ranges::any_of(results,
                               [](const auto& r) { return r.status == CheckStatus::Unknown; });
}

bool CheckReport::failsAsAWhole() const {
    return !transitionRelationConsistent ||
           (strictVacuity && (!assumptionsConsistent || hasVacuousProperties()));
}

bool CheckReport::allPassed() const {
    return !failsAsAWhole() &&
           std::ranges::all_of(results, [](const auto& r) { return r.passed(); });
}

bool CheckReport::allProven() const {
    if (!transitionRelationConsistent)
        return false;
    if (results.empty())
        return true;
    if (failsAsAWhole())
        return false;
    const bool hasAssert =
        std::ranges::any_of(results, [](const auto& r) { return !r.isCover(); });
    return hasAssert && std::ranges::all_of(results, [](const auto& r) {
               return r.isCover() ? r.covered() : r.proven();
           });
}

bool VacuityReport::hasVacuousProperties() const {
    return std::ranges::any_of(
        properties, [](const auto& p) { return !p.triggered && !p.triggerUnknown; });
}

bool VacuityReport::hasUnknownVacuity() const {
    return std::ranges::any_of(properties, [](const auto& p) { return p.triggerUnknown; });
}

bool VacuityReport::ok() const {
    return transitionRelationConsistent && assumptionsConsistent && !hasVacuousProperties() &&
           !hasUnknownVacuity();
}

} // namespace formalrnm
