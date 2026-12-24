// SPDX-License-Identifier: MIT
#include "wire_order.hpp"

#include <vector>

namespace formalrnm::smt {

WireOrder computeWireOrder(const ir::TransitionSystem& ts) {
    std::vector<ir::ExprPtr> definitions;
    definitions.reserve(ts.signals.size());
    for (const auto& sig : ts.signals)
        definitions.push_back(sig.kind == ir::SignalKind::Wire ? sig.def : nullptr);
    return ir::orderDefinitions(definitions);
}

} // namespace formalrnm::smt
