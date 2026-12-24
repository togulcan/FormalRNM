// SPDX-License-Identifier: MIT
#include "model_checker.hpp"

#include "bmc.hpp"
#include "property_search.hpp"

#include <stdexcept>
#include <string>

namespace formalrnm {

namespace {

/// Appends the warnings that follow from one property result (vacuity, trace lifting).
void appendResultWarnings(const PropertyResult& res, std::vector<std::string>& warnings) {
    if (!res.isCover() && res.vacuous) {
        warnings.push_back("property '" + res.name + "' is vacuous: " + res.detail);
    } else if (!res.isCover() && res.vacuityUnknown) {
        warnings.push_back("vacuity check for property '" + res.name +
                           "' is inconclusive: " + res.detail);
    }
    if (res.cex && !res.cex->warning.empty())
        warnings.push_back(res.name + ": " + res.cex->warning);
}

} // namespace

CheckReport ModelChecker::check(const ir::TransitionSystem& ts,
                                const CheckOptions& options) const {
    if (ts.floatingPoint)
        throw std::logic_error("a system for replaying traces cannot be proven");

    CheckReport report;
    report.depth = options.depth;
    report.engine = engineKind();
    report.strictVacuity = options.strictVacuity;
    report.warnings = ts.warnings;

    const Targets targets = ts.selectCheckables(options.property);
    if (targets.empty()) {
        report.warnings.push_back(
            "the design has no assert or cover properties; nothing was checked");
    }

    const ConsistencyChecker consistency(ts);
    consistency.recordTransitionRelation(consistency.checkTransitionRelation(options), report);
    if (!report.transitionRelationConsistent || options.depth == 0) {
        for (const auto* prop : targets) {
            PropertyResult& res = report.results.emplace_back(prover::initialResult(*prop));
            if (report.trConflictCycle) {
                res.status = CheckStatus::Unknown;
                res.detail = consistency.transitionConflictMessage(*report.trConflictCycle);
            }
        }
        return report;
    }

    if (options.checkVacuity && (targets.empty() || !checksAssumptions(ts, options)))
        consistency.recordAssumptions(consistency.checkAssumptions(options), report);
    if (targets.empty())
        return report;

    run(ts, targets, options, report);
    for (const auto& res : report.results)
        appendResultWarnings(res, report.warnings);
    return report;
}

bool ModelChecker::checksAssumptions(const ir::TransitionSystem&, const CheckOptions&) const {
    return false;
}

std::unique_ptr<ModelChecker> ModelChecker::create(Engine engine) {
    switch (engine) {
        case Engine::Bmc: return std::make_unique<BmcEngine>();
        case Engine::KInduction: return std::make_unique<KInductionEngine>();
        case Engine::Spacer: return std::make_unique<SpacerEngine>();
    }
    throw std::invalid_argument("unknown verification engine");
}

CheckReport check(const ir::TransitionSystem& ts, const CheckOptions& options) {
    return ModelChecker::create(options.engine)->check(ts, options);
}

CheckReport proveKInduction(const ir::TransitionSystem& ts, const CheckOptions& options) {
    CheckOptions opts = options;
    opts.engine = Engine::KInduction;
    return check(ts, opts);
}

} // namespace formalrnm
