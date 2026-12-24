// SPDX-License-Identifier: MIT
#include "spacer_engine.hpp"

#include "bmc_engine.hpp"
#include "smt_exporter.hpp"
#include "unrolling_session.hpp"

#include <algorithm>
#include <chrono>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace formalrnm {

namespace {

using prover::GoalCheckResult;
using prover::ScopedPropertyTarget;
using prover::UnrollingSession;

/// The goal that must never be reachable: a violation, or for covers the cover point itself.
z3::expr badGoal(UnrollingSession& session, uint32_t t, const ir::Property& prop) {
    return prop.kind == ir::Property::Kind::Cover ? session.encoder().encodeCoverHit(t, prop)
                                                  : session.encoder().encodePropertyViolation(t, prop);
}

/// An inductive invariant over the state variables of a TransitionSystem, in id order.
class Invariant {
public:
    /// Reads the exporter's predicate `Inv`. If Z3 eliminated it, "true" is the candidate.
    Invariant(z3::context& ctx, const z3::model& model) : body_(ctx.bool_val(true)) {
        for (unsigned i = 0; i < model.num_consts(); ++i) {
            if (model.get_const_decl(i).name().str() == "Inv")
                body_ = model.get_const_interp(model.get_const_decl(i));
        }
        for (unsigned i = 0; i < model.num_funcs(); ++i) {
            if (model.get_func_decl(i).name().str() == "Inv")
                body_ = asExpr(ctx, model.get_func_interp(model.get_func_decl(i)));
        }
    }

    /// The invariant on the state of cycle `t` in `session`.
    z3::expr at(UnrollingSession& session, const ir::TransitionSystem& ts, uint32_t t) const {
        z3::context& dst = session.ctx();
        z3::expr body(dst, Z3_translate(body_.ctx(), body_, dst));
        z3::expr_vector args(dst);
        for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
            if (ts.signals[id].kind == ir::SignalKind::State)
                args.push_back(session.encoder().sigVar(t, id));
        }
        return args.empty() ? body : body.substitute(args);
    }

private:
    /// Argument `i` of the predicate becomes the variable with de Bruijn index `i`.
    static z3::expr asExpr(z3::context& ctx, const z3::func_interp& fi) {
        z3::expr body = fi.else_value();
        for (unsigned i = 0; i < fi.num_entries(); ++i) {
            z3::func_entry entry = fi.entry(i);
            z3::expr match = ctx.bool_val(true);
            for (unsigned a = 0; a < entry.num_args(); ++a) {
                z3::expr arg = entry.arg(a);
                match = match && z3::expr(ctx, Z3_mk_bound(ctx, a, arg.get_sort())) == arg;
            }
            body = z3::ite(match, entry.value(), body);
        }
        return body;
    }

    z3::expr body_;
};

/// Confirms with the encoding used by BMC that `inv` holds initially, is preserved by every
/// transition, and excludes the bad states.
bool confirmInvariant(const Invariant& inv, const ir::TransitionSystem& ts,
                      const ir::Property& prop, uint32_t timeoutMs, uint64_t rlimit) {
    auto unsat = [](UnrollingSession& session, const z3::expr& goal, uint32_t t) {
        return session.checkGoal(goal, t, /*extractTrace=*/false).status == z3::unsat;
    };

    UnrollingSession init(ts, timeoutMs, rlimit, "si");
    init.step(0, /*constrainInit=*/true);
    if (!unsat(init, !inv.at(init, ts, 0), 0))
        return false;

    UnrollingSession trans(ts, timeoutMs, rlimit, "st");
    trans.allowIdleCycles();
    trans.step(0, /*constrainInit=*/false);
    trans.addConstraint(inv.at(trans, ts, 0));
    if (!unsat(trans, badGoal(trans, 0, prop), 0))
        return false;
    trans.step(1, /*constrainInit=*/false);
    return unsat(trans, !inv.at(trans, ts, 1), 1);
}

enum class Outcome : uint8_t { Safe, Reachable, Inconclusive };

struct SpacerResult {
    Outcome outcome = Outcome::Inconclusive;
    std::string reason;
};

SpacerResult runSpacer(const ir::TransitionSystem& ts, const ir::Property& prop,
                       uint32_t timeoutMs, uint64_t rlimit) {
    try {
        z3::context ctx;
        z3::solver horn(ctx, "HORN");
        z3::params p(ctx);
        p.set("timeout", static_cast<unsigned>(timeoutMs));
        if (rlimit > 0) {
            p.set("rlimit", static_cast<unsigned>(std::min<uint64_t>(
                                rlimit, std::numeric_limits<unsigned>::max())));
        }
        horn.set(p);
        const std::string chc = exportSmt(ts, {.format = SmtFormat::Chc,
                                               .target = &prop,
                                               .enableCoi = false,
                                               .includeCheckSat = false});
        horn.from_string(chc.c_str());
        switch (horn.check()) {
            case z3::unsat: return {Outcome::Reachable, {}};
            case z3::unknown: return {Outcome::Inconclusive, horn.reason_unknown()};
            case z3::sat: break;
        }
        if (!confirmInvariant(Invariant(ctx, horn.get_model()), ts, prop, timeoutMs, rlimit))
            return {Outcome::Inconclusive, "invariant could not be confirmed"};
        return {Outcome::Safe, {}};
    } catch (const z3::exception& ex) {
        return {Outcome::Inconclusive, ex.msg()};
    }
}

/// Searches beyond `fromCycle` for the trace of a violation that Spacer reported.
std::optional<Counterexample> findDeepTrace(const ScopedPropertyTarget& target,
                                            const ir::TransitionSystem& origTs, uint32_t fromCycle,
                                            uint32_t timeoutMs, uint64_t rlimit) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    UnrollingSession session(*target.ts, timeoutMs, rlimit, "d");
    for (uint32_t t = 0; std::chrono::steady_clock::now() < deadline; ++t) {
        session.step(t, /*constrainInit=*/true);
        if (t < fromCycle)
            continue;
        GoalCheckResult chk =
            session.checkGoal(badGoal(session, t, *target.prop), t, /*extractTrace=*/true);
        if (chk.status == z3::sat)
            return target.maybeLift(std::move(*chk.trace), origTs, timeoutMs);
        if (chk.status == z3::unknown)
            break;
    }
    return std::nullopt;
}

void decide(const ir::TransitionSystem& ts, const ir::Property& prop, const CheckOptions& options,
            PropertyResult& res) {
    const bool open = res.status == CheckStatus::Pass || res.status == CheckStatus::Unreachable ||
                      res.status == CheckStatus::Unknown;
    if (!open)
        return;

    const uint32_t timeoutMs =
        options.timeoutMs > 0 ? options.timeoutMs : SpacerEngine::kDefaultTimeoutMs;
    const ScopedPropertyTarget target(ts, prop, options.enableCoi);
    const SpacerResult spacer = runSpacer(*target.ts, *target.prop, timeoutMs, options.rlimit);

    // Keeps a vacuity remark from BMC, which stays valid for a proven assertion.
    auto note = [&](const std::string& msg) {
        const bool keep = res.vacuous || res.vacuityUnknown;
        res.detail = keep && !res.detail.empty() ? res.detail + "; " + msg : msg;
    };

    switch (spacer.outcome) {
        case Outcome::Safe:
            res.status = res.isCover() ? CheckStatus::Unreachable : CheckStatus::Proven;
            note(res.isCover() ? "unreachable at any depth (inductive invariant)"
                               : "inductive invariant");
            return;
        case Outcome::Reachable: {
            // BMC has excluded the cycles below `depth`, unless it gave up.
            const uint32_t from = res.status == CheckStatus::Unknown ? 0 : options.depth;
            if (auto cex = findDeepTrace(target, ts, from, timeoutMs, options.rlimit)) {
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
        case Outcome::Inconclusive: {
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

CheckReport SpacerEngine::check(const ir::TransitionSystem& ts, const CheckOptions& options) const {
    CheckReport report = BmcEngine().check(ts, options);
    report.engine = Engine::Spacer;
    if (options.depth == 0 || !report.transitionRelationConsistent)
        return report;

    // Per-property warnings are rebuilt below, because the verdicts may change.
    for (const auto& res : report.results) {
        std::vector<std::string> stale;
        prover::appendResultWarnings(res, stale);
        for (const auto& w : stale)
            std::erase(report.warnings, w);
    }

    // BMC reports one result per selected property, in the same order.
    const auto props = ts.selectCheckables(options.property);
    if (props.size() != report.results.size())
        throw std::logic_error("BMC results do not match the selected properties");
    UnrollingSession::runParallel(props.size(), options.jobs,
                                  [&](size_t i) { decide(ts, *props[i], options, report.results[i]); });

    for (const auto& res : report.results)
        prover::appendResultWarnings(res, report.warnings);
    return report;
}

} // namespace formalrnm
