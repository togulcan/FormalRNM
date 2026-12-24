// SPDX-License-Identifier: MIT
#include "signal_pruning.hpp"

#include "signal_remapper.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace formalrnm::ir {

void keepSignals(TransitionSystem& ts, const std::vector<bool>& keep) {
    if (std::find(keep.begin(), keep.end(), false) == keep.end())
        return;
    std::vector<std::optional<SignalId>> newId(ts.signals.size());
    TransitionSystem out = ts.withoutContents();
    out.properties = std::move(ts.properties);
    for (SignalId id = 0; id < ts.signals.size(); ++id) {
        if (keep.at(id))
            newId[id] = out.addSignal(std::move(ts.signals[id]));
    }
    SignalRemapper remapper(newId);
    out.forEachExpr([&](ExprPtr& e) { e = remapper.remap(e); });
    ts = std::move(out);
}

} // namespace formalrnm::ir
