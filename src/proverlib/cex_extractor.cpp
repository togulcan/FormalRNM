// SPDX-License-Identifier: MIT
#include "cex_extractor.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>

namespace formalrnm::prover {

namespace {

void pinSignalValue(z3::context& ctx, z3::solver& solver, const z3::expr& v,
                    const TraceValue& val) {
    if (val.isReal()) {
        solver.add(v == ctx.real_val(val.rational.c_str()));
    } else {
        const uint32_t w = static_cast<uint32_t>(val.bits.size());
        std::unique_ptr<bool[]> bits(new bool[w]);
        for (uint32_t i = 0; i < w; ++i)
            bits[i] = (val.bits[w - 1 - i] == '1'); // LSB first
        solver.add(v == ctx.bv_val(w, bits.get()));
    }
}

} // namespace

CounterexampleExtractor::CounterexampleExtractor(Z3TsEncoder& encoder) : encoder_(encoder) {}

TraceCycle CounterexampleExtractor::extractCycle(const z3::model& model, uint32_t encCycle,
                                                 uint32_t outCycle) const {
    const auto& ts = encoder_.ts();
    TraceCycle row;
    row.cycle = outCycle;
    row.values.reserve(ts.signals.size());

    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        const auto& sig = ts.signals[id];
        z3::expr val = model.eval(encoder_.sigVar(encCycle, id), /*model_completion=*/true);

        if (sig.sort.isReal()) {
            std::string exactStr;
            double approx = 0.0;
            if (!val.is_numeral(exactStr))
                exactStr = val.to_string();
            if (!val.is_numeral(approx))
                approx = 0.0;
            row.values.push_back(TraceValue::real(std::move(exactStr), approx));
        } else {
            std::string binStr;
            if (!val.as_binary(binStr)) {
                binStr.assign(sig.sort.width, '0');
            } else if (binStr.size() < sig.sort.width) {
                binStr.insert(0, sig.sort.width - binStr.size(), '0');
            } else if (binStr.size() > sig.sort.width) {
                binStr = binStr.substr(binStr.size() - sig.sort.width);
            }
            row.values.push_back(TraceValue::bv(std::move(binStr)));
        }
    }
    return row;
}

Counterexample CounterexampleExtractor::extract(const z3::model& model, uint32_t failCycle) const {
    Counterexample cex;
    cex.failCycle = failCycle;
    cex.cycles.reserve(failCycle + 1);
    for (uint32_t t = 0; t <= failCycle; ++t)
        cex.cycles.push_back(extractCycle(model, t, t));
    return cex;
}

Counterexample CounterexampleExtractor::lift(const Counterexample& prunedCex,
                                             const ir::TransitionSystem& origTs,
                                             const CoiResult& coi,
                                             std::vector<std::string>* warnings,
                                             uint32_t timeoutMs) {
    if (coi.removedSignalCount() == 0)
        return prunedCex;

    // Reconstruct pruned signals one cycle at a time so solver work scales linearly
    // with trace depth (O(depth)) instead of accumulating multi-cycle BV/LIA bridges.
    // Soundness: CoiPruner preserves every Assume and its full backward cone, so no
    // pruned signal can constrain any COI signal or assumption at later cycles.
    const auto deadline =
        std::chrono::steady_clock::now() +
        std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : kDefaultLiftTimeoutMs);
    const std::string step = origTs.stepName();
    std::string failReason;
    try {
        Counterexample lifted;
        lifted.failCycle = prunedCex.failCycle;
        lifted.cycles.reserve(prunedCex.failCycle + 1);
        bool ok = true;

        for (uint32_t t = 0; t <= prunedCex.failCycle; ++t) {
            z3::context ctx;
            z3::solver solver(ctx, z3::solver::simple{});
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            z3::params params(ctx);
            params.set("timeout", static_cast<unsigned>(std::max<int64_t>(left.count(), 1)));
            solver.set(params);
            Z3TsEncoder enc(origTs, ctx, "r");

            const auto& pRow = prunedCex.cycles[t];
            if (t == 0) {
                enc.assertCycleConstraints(solver, 0, /*constrainInit=*/true);
                for (ir::SignalId pId = 0; pId < coi.prunedToOrig.size(); ++pId) {
                    pinSignalValue(ctx, solver, enc.sigVar(0, coi.prunedToOrig[pId]),
                                   pRow.values[pId]);
                }
                z3::check_result chk = solver.check();
                if (chk != z3::sat) {
                    failReason = (chk == z3::unsat)
                                     ? "unsat at " + step + " 0"
                                     : ("unknown at " + step + " 0: " + solver.reason_unknown());
                    ok = false;
                    break;
                }
                lifted.cycles.push_back(
                    CounterexampleExtractor(enc).extractCycle(solver.get_model(), 0, 0));
            } else {
                const auto& prevRow = lifted.cycles[t - 1];
                for (ir::SignalId origId = 0; origId < origTs.signals.size(); ++origId)
                    pinSignalValue(ctx, solver, enc.sigVar(0, origId), prevRow.values[origId]);
                for (ir::SignalId pId = 0; pId < coi.prunedToOrig.size(); ++pId) {
                    pinSignalValue(ctx, solver, enc.sigVar(1, coi.prunedToOrig[pId]),
                                   pRow.values[pId]);
                }
                enc.assertCycleConstraints(solver, 1, /*constrainInit=*/false);
                z3::check_result chk = solver.check();
                if (chk != z3::sat) {
                    failReason = (chk == z3::unsat)
                                     ? ("unsat at " + step + " " + std::to_string(t))
                                     : ("unknown at " + step + " " + std::to_string(t) + ": " +
                                        solver.reason_unknown());
                    ok = false;
                    break;
                }
                lifted.cycles.push_back(
                    CounterexampleExtractor(enc).extractCycle(solver.get_model(), 1, t));
            }
        }
        if (ok)
            return lifted;
    } catch (const std::exception& ex) {
        failReason = ex.what();
    } catch (...) {
        failReason = "unexpected error";
    }

    // Honest fallback: never fabricate zeros for pruned signals; mark them unknown ('?'/'x')
    // and attach a diagnostic warning so traces/VCDs cannot mislead the user.
    Counterexample lifted;
    lifted.failCycle = prunedCex.failCycle;
    lifted.hasUnknownSignals = true;
    lifted.warning = "COI counterexample reconstruction failed (" +
                     (failReason.empty() ? "solver error" : failReason) +
                     "); pruned signals are marked '?' (unknown)";
    if (warnings)
        warnings->push_back(lifted.warning);
    lifted.cycles.reserve(prunedCex.cycles.size());

    for (const auto& pRow : prunedCex.cycles) {
        TraceCycle row;
        row.cycle = pRow.cycle;
        row.values.reserve(origTs.signals.size());
        for (ir::SignalId origId = 0; origId < origTs.signals.size(); ++origId) {
            if (auto pId = coi.origToPruned[origId]; pId && *pId < pRow.values.size()) {
                row.values.push_back(pRow.values[*pId]);
            } else {
                const auto& sig = origTs.signals[origId];
                if (sig.sort.isReal())
                    row.values.push_back(TraceValue::unknownReal());
                else
                    row.values.push_back(TraceValue::unknownBV(sig.sort.width));
            }
        }
        lifted.cycles.push_back(std::move(row));
    }
    return lifted;
}

} // namespace formalrnm::prover
