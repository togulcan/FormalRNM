// SPDX-License-Identifier: MIT
#include "cex_extractor.hpp"

#include <string>
#include <utility>

namespace formalrnm::prover {

namespace {

TraceValue realValue(const z3::expr& val) {
    std::string exact;
    double approx = 0.0;
    if (!val.is_numeral(exact))
        exact = val.to_string();
    if (!val.is_numeral(approx))
        approx = 0.0;
    return TraceValue::real(std::move(exact), approx);
}

TraceValue bitVectorValue(const z3::expr& val, uint32_t width) {
    std::string bits;
    if (!val.as_binary(bits))
        bits.clear();
    // Z3 omits leading zeros.
    if (bits.size() < width)
        bits.insert(0, width - bits.size(), '0');
    return TraceValue::bv(bits.substr(bits.size() - width));
}

} // namespace

TraceCycle CounterexampleExtractor::extractCycle(const z3::model& model, uint32_t encCycle,
                                                 uint32_t outCycle) const {
    const auto& signals = encoder_.ts().signals;
    TraceCycle row;
    row.cycle = outCycle;
    row.values.reserve(signals.size());
    for (ir::SignalId id = 0; id < signals.size(); ++id) {
        const z3::expr val =
            model.eval(encoder_.sigVar(encCycle, id), /*model_completion=*/true);
        const ir::Sort& sort = signals[id].sort;
        row.values.push_back(sort.isReal() ? realValue(val) : bitVectorValue(val, sort.width));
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

} // namespace formalrnm::prover
