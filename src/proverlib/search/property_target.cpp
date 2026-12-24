// SPDX-License-Identifier: MIT
#include "property_target.hpp"

#include "trace_lifter.hpp"

#include <stdexcept>

namespace formalrnm::prover {

PropertyTarget::PropertyTarget(const ir::TransitionSystem& origTs, const ir::Property& origProp,
                               bool enableCoi) :
    origTs_(origTs), ts_(&origTs), prop_(&origProp) {
    if (!enableCoi)
        return;
    coi_ = CoiPruner(origTs).pruneTo({&origProp});
    ts_ = &coi_->pruned;
    const auto kept = ts_->checkables();
    if (kept.size() != 1) {
        throw std::logic_error("COI pruning must keep exactly the target property: " +
                               origProp.name);
    }
    prop_ = kept.front();
}

Counterexample PropertyTarget::lift(Counterexample trace, uint32_t timeoutMs) const {
    return coi_ ? TraceLifter(origTs_, *coi_, timeoutMs).lift(trace) : trace;
}

} // namespace formalrnm::prover
