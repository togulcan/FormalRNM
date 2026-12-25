// SPDX-License-Identifier: MIT
#include "trace_lifter.hpp"

#include "cex_extractor.hpp"
#include "z3_encoder.hpp"

#include <z3++.h>

#include <algorithm>
#include <memory>
#include <utility>

namespace formalrnm::prover {

namespace {

z3::expr realConstant(z3::context& ctx, const TraceValue& val) {
    if (!val.isIrrational())
        return ctx.real_val(val.rational.c_str());
    // Of Z3's interfaces, only the parser accepts irrational numbers.
    const std::string script = "(declare-const v Real)(assert (= v " + val.rational + "))";
    return ctx.parse_string(script.c_str())[0].arg(1);
}

/// True if nothing defines the value of `sig` in a cycle, the first one or a later one.
bool isFree(const ir::Signal& sig, bool isFirst) {
    switch (sig.kind) {
        case ir::SignalKind::Input: return true;
        case ir::SignalKind::Wire: return !sig.def;
        case ir::SignalKind::State: return isFirst && !sig.init;
    }
    return false;
}

TraceValue zero(const ir::Sort& sort) {
    return sort.isReal() ? TraceValue::real("0", 0.0)
                         : TraceValue::bv(std::string(sort.width, '0'));
}

void pinValue(z3::solver& solver, const z3::expr& var, const TraceValue& val) {
    z3::context& ctx = solver.ctx();
    if (val.isReal()) {
        solver.add(var == realConstant(ctx, val));
        return;
    }
    const auto width = static_cast<uint32_t>(val.bits.size());
    const std::unique_ptr<bool[]> bits(new bool[width]);
    for (uint32_t i = 0; i < width; ++i)
        bits[i] = (val.bits[width - 1 - i] == '1'); // LSB first
    solver.add(var == ctx.bv_val(width, bits.get()));
}

} // namespace

TraceLifter::TraceLifter(const ir::TransitionSystem& origTs, const CoiResult& coi,
                         uint32_t timeoutMs) :
    origTs_(origTs), coi_(coi), budget_(timeoutMs > 0 ? timeoutMs : kDefaultTimeoutMs) {}

Counterexample TraceLifter::lift(const Counterexample& pruned) {
    if (coi_.removedSignalCount() == 0)
        return pruned;

    // Reconstruct pruned signals one cycle at a time so solver work scales linearly
    // with trace depth (O(depth)) instead of accumulating multi-cycle BV/LIA bridges.
    // Soundness: CoiPruner preserves every Assume and its full backward cone, so no
    // pruned signal can constrain any COI signal or assumption at later cycles.
    deadline_ = std::chrono::steady_clock::now() + budget_;
    try {
        Counterexample lifted;
        lifted.failCycle = pruned.failCycle;
        lifted.cycles.reserve(pruned.failCycle + 1);
        for (uint32_t t = 0; t <= pruned.failCycle; ++t) {
            const TraceCycle* previous = t > 0 ? &lifted.cycles.back() : nullptr;
            lifted.cycles.push_back(liftCycle(pruned.cycles[t], previous, t));
        }
        return lifted;
    } catch (const std::exception& ex) {
        return markUnknown(pruned, ex.what());
    }
}

TraceCycle TraceLifter::liftCycle(const TraceCycle& pruned, const TraceCycle* previous,
                                  uint32_t cycle) const {
    z3::context ctx;
    auto isIrrational = [](const TraceValue& v) { return v.isIrrational(); };
    const bool irrational = std::ranges::any_of(pruned.values, isIrrational) ||
                            (previous && std::ranges::any_of(previous->values, isIrrational));
    // Of Z3's solvers, only this one accepts irrational numbers together with conversions.
    z3::solver solver = irrational ? z3::tactic(ctx, "qfnra-nlsat").mk_solver()
                                   : z3::solver(ctx, z3::solver::simple{});
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline_ - std::chrono::steady_clock::now());
    z3::params params(ctx);
    params.set("timeout", static_cast<unsigned>(std::max<int64_t>(left.count(), 1)));
    solver.set(params);
    Z3TsEncoder encoder(origTs_, ctx, "r", irrational ? LowBits::Direct : LowBits::Linear);

    auto pinPruned = [&](uint32_t t) {
        for (ir::SignalId id = 0; id < coi_.prunedToOrig.size(); ++id)
            pinValue(solver, encoder.sigVar(t, coi_.prunedToOrig[id]), pruned.values[id]);
    };

    const uint32_t t = previous ? 1 : 0;
    if (previous) {
        for (ir::SignalId id = 0; id < origTs_.signals.size(); ++id)
            pinValue(solver, encoder.sigVar(0, id), previous->values[id]);
        pinPruned(t);
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/false);
    } else {
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true);
        pinPruned(t);
    }

    if (irrational) {
        // It is slow to choose the remaining values, and any value will do.
        for (ir::SignalId id = 0; id < origTs_.signals.size(); ++id) {
            if (!coi_.origToPruned[id] && isFree(origTs_.signals[id], /*isFirst=*/!previous))
                pinValue(solver, encoder.sigVar(t, id), zero(origTs_.signals[id].sort));
        }
    }

    const std::string at = std::string(" at ") + origTs_.stepName() + " " + std::to_string(cycle);
    switch (solver.check()) {
        case z3::sat: break;
        case z3::unsat: throw Failure("unsat" + at);
        case z3::unknown: throw Failure("unknown" + at + ": " + solver.reason_unknown());
    }
    return CounterexampleExtractor(encoder).extractCycle(solver.get_model(), t, cycle);
}

Counterexample TraceLifter::markUnknown(const Counterexample& pruned,
                                        const std::string& reason) const {
    // Honest fallback: never fabricate zeros for pruned signals; mark them unknown ('?'/'x')
    // and attach a diagnostic warning so traces/VCDs cannot mislead the user.
    Counterexample out;
    out.failCycle = pruned.failCycle;
    out.hasUnknownSignals = true;
    out.warning = "COI counterexample reconstruction failed (" +
                  (reason.empty() ? "solver error" : reason) +
                  "); pruned signals are marked '?' (unknown)";
    out.cycles.reserve(pruned.cycles.size());
    for (const auto& prunedRow : pruned.cycles) {
        TraceCycle row;
        row.cycle = prunedRow.cycle;
        row.values.reserve(origTs_.signals.size());
        for (ir::SignalId id = 0; id < origTs_.signals.size(); ++id) {
            const ir::Sort& sort = origTs_.signals[id].sort;
            if (auto kept = coi_.origToPruned[id]; kept && *kept < prunedRow.values.size())
                row.values.push_back(prunedRow.values[*kept]);
            else if (sort.isReal())
                row.values.push_back(TraceValue::unknownReal());
            else
                row.values.push_back(TraceValue::unknownBV(sort.width));
        }
        out.cycles.push_back(std::move(row));
    }
    return out;
}

} // namespace formalrnm::prover
