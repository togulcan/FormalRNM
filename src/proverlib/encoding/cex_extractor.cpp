// SPDX-License-Identifier: MIT
#include "cex_extractor.hpp"

#include "rational.hpp"

#include <algorithm>
#include <limits>
#include <string>
#include <utility>

namespace formalrnm::prover {

namespace {

/// The double nearest to an irrational number.
double irrationalToDouble(const z3::expr& val) {
    // Z3 cuts the decimals off, so ask for many more digits than a double has.
    constexpr std::ptrdiff_t kSignificantDigits = 40;
    constexpr int kMaxDecimals = 512; // the smallest double is about 5e-324
    std::string text;
    for (int decimals = 64; decimals <= kMaxDecimals; decimals *= 2) {
        text = val.get_decimal_string(decimals);
        if (text.ends_with('?')) // marks an inexact number
            text.pop_back();
        const auto first = std::find_if(text.begin(), text.end(),
                                        [](char c) { return c >= '1' && c <= '9'; });
        if (text.end() - first > kSignificantDigits)
            break;
    }
    if (const auto value = ir::parseDouble(text))
        return *value;
    // Beyond the range of a double, on either side.
    if (text.find_first_of("123456789") > text.find('.'))
        return 0.0;
    const double infinity = std::numeric_limits<double>::infinity();
    return text.starts_with('-') ? -infinity : infinity;
}

TraceValue realValue(const z3::expr& val) {
    if (val.is_algebraic())
        return TraceValue::real(val.to_string(), irrationalToDouble(val));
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
