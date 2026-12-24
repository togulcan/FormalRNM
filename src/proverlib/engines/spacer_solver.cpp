// SPDX-License-Identifier: MIT
#include "spacer_solver.hpp"

#include "property_search.hpp"
#include "smt_exporter.hpp"
#include "unrolling_session.hpp"

#include <z3++.h>

namespace formalrnm::prover {

namespace {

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
                      const ir::Property& prop, const SolverLimits& limits) {
    auto unsat = [](UnrollingSession& session, const z3::expr& goal, uint32_t t) {
        return session.checkGoal(goal, t, /*extractTrace=*/false).status == z3::unsat;
    };

    UnrollingSession init(ts, limits, "si");
    init.step(0, /*constrainInit=*/true);
    if (!unsat(init, !inv.at(init, ts, 0), 0))
        return false;

    UnrollingSession trans(ts, limits, "st");
    trans.allowIdleCycles();
    trans.step(0, /*constrainInit=*/false);
    trans.addConstraint(inv.at(trans, ts, 0));
    if (!unsat(trans, encodeGoal(trans, prop, 0), 0))
        return false;
    trans.step(1, /*constrainInit=*/false);
    return unsat(trans, !inv.at(trans, ts, 1), 1);
}

} // namespace

SpacerResult runSpacer(const ir::TransitionSystem& ts, const ir::Property& prop,
                       const SolverLimits& limits) {
    try {
        z3::context ctx;
        z3::solver horn(ctx, "HORN");
        limits.applyTo(horn);
        const std::string chc = exportSmt(ts, {.format = SmtFormat::Chc,
                                               .target = &prop,
                                               .enableCoi = false,
                                               .includeCheckSat = false});
        horn.from_string(chc.c_str());
        switch (horn.check()) {
            case z3::unsat: return {SpacerOutcome::Reachable, {}};
            case z3::unknown: return {SpacerOutcome::Inconclusive, horn.reason_unknown()};
            case z3::sat: break;
        }
        if (!confirmInvariant(Invariant(ctx, horn.get_model()), ts, prop, limits))
            return {SpacerOutcome::Inconclusive, "invariant could not be confirmed"};
        return {SpacerOutcome::Safe, {}};
    } catch (const z3::exception& ex) {
        return {SpacerOutcome::Inconclusive, ex.msg()};
    }
}

} // namespace formalrnm::prover
