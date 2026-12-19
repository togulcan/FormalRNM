// SPDX-License-Identifier: MIT
#include "cex_extractor.hpp"

#include <memory>
#include <string>

namespace formalrnm::prover {

CounterexampleExtractor::CounterexampleExtractor(Z3TsEncoder& encoder) : encoder_(encoder) {}

Counterexample CounterexampleExtractor::extract(const z3::model& model, uint32_t failCycle) const {
    const auto& ts = encoder_.ts();
    Counterexample cex;
    cex.failCycle = failCycle;
    cex.cycles.reserve(failCycle + 1);

    for (uint32_t t = 0; t <= failCycle; ++t) {
        TraceCycle row;
        row.cycle = t;
        row.values.reserve(ts.signals.size());

        for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
            const auto& sig = ts.signals[id];
            z3::expr val = model.eval(encoder_.sigVar(t, id), /*model_completion=*/true);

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
        cex.cycles.push_back(std::move(row));
    }
    return cex;
}

Counterexample CounterexampleExtractor::lift(const Counterexample& prunedCex,
                                             const ir::TransitionSystem& origTs,
                                             const CoiResult& coi) {
    if (coi.removedSignalCount() == 0)
        return prunedCex;

    // Reconstruct pruned signals by pinning COI witness values on origTs.
    try {
        z3::context ctx;
        z3::solver solver(ctx);
        Z3TsEncoder enc(origTs, ctx, "r");

        for (uint32_t t = 0; t <= prunedCex.failCycle; ++t) {
            enc.assertCycleConstraints(solver, t, /*constrainInit=*/true);
            const auto& pRow = prunedCex.cycles[t];
            for (ir::SignalId pId = 0; pId < coi.prunedToOrig.size(); ++pId) {
                ir::SignalId origId = coi.prunedToOrig[pId];
                const auto& val = pRow.values[pId];
                z3::expr v = enc.sigVar(t, origId);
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
        }
        if (solver.check() == z3::sat)
            return CounterexampleExtractor(enc).extract(solver.get_model(), prunedCex.failCycle);
    } catch (...) {
        // Fall through to zero-fill fallback if reconstruction fails.
    }

    Counterexample lifted;
    lifted.failCycle = prunedCex.failCycle;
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
                    row.values.push_back(TraceValue::real("0", 0.0));
                else
                    row.values.push_back(TraceValue::bv(std::string(sig.sort.width, '0')));
            }
        }
        lifted.cycles.push_back(std::move(row));
    }
    return lifted;
}

} // namespace formalrnm::prover
