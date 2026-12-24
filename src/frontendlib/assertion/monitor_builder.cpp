// SPDX-License-Identifier: MIT
#include "monitor_builder.hpp"

#include "convert.hpp"
#include "sva_syntax.hpp"

namespace formalrnm::frontend {

ir::ExprPtr MonitorBuilder::hasPast(const PastReqs& reqs) {
    // Sampled-value functions keep sampling while `disable iff` holds (IEEE 1800 §16.9.3,
    // §16.12), so the guard must NOT depend on the disable condition: the first cycle after reset
    // release is checked.
    ir::ExprPtr guard = ir::mkTrue();
    ir::ExprPtr cur = ir::mkTrue();
    for (uint32_t k = 0; k < reqs.ticks; ++k)
        cur = ts().ref(
            ctx_.synthesizeMonitor("has_past", ir::Sort::boolean(), ir::mkFalse(), cur));
    guard = ir::mkAnd(guard, cur);

    for (const auto& g : reqs.gated) {
        cur = ir::mkTrue();
        for (uint32_t k = 0; k < g.ticks; ++k) {
            const auto id =
                ctx_.synthesizeMonitor("has_past_g", ir::Sort::boolean(), ir::mkFalse(), nullptr);
            const ir::ExprPtr self = ts().ref(id);
            ts().signals[id].next = ir::mkIte(g.gate, cur, self);
            cur = self;
        }
        guard = ir::mkAnd(guard, cur);
    }
    return guard;
}

ir::ExprPtr MonitorBuilder::whenHasPast(const PastReqs& reqs, const ir::ExprPtr& cond) {
    return reqs.empty() ? cond : ir::mkAnd(cond, hasPast(reqs));
}

ir::ExprPtr MonitorBuilder::delay(const ir::ExprPtr& sig, uint32_t dMin, uint32_t dMax,
                                  const ir::ExprPtr& disableCond) {
    if (dMax > kMaxSequenceDelay)
        throw ConvertError("SVA sequence delay exceeds maximum supported bound (64)");
    if (dMin > dMax)
        throw ConvertError("invalid SVA sequence delay range");

    const ir::ExprPtr notDisabled = ir::mkNot(disableCond);
    ir::ExprPtr prev = sig;
    ir::ExprPtr result = dMin == 0 ? sig : ir::mkFalse();
    for (uint32_t k = 1; k <= dMax; ++k) {
        prev = ts().ref(ctx_.synthesizeObligation("seq", ir::mkAnd(notDisabled, prev)));
        if (k >= dMin)
            result = ir::mkOr(result, prev);
    }
    return result;
}

} // namespace formalrnm::frontend
