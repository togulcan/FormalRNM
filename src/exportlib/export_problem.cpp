// SPDX-License-Identifier: MIT
#include "export_problem.hpp"

#include <algorithm>

namespace formalrnm::smt {

ExportProblem::ExportProblem(const ir::TransitionSystem& ts, const SmtExportOptions& options) :
    original_(ts) {
    targets_ = options.target ? std::vector<const ir::Property*>{options.target}
                              : ts.selectCheckables(options.property);
    auto isAssert = [](const ir::Property* p) { return p->kind == ir::Property::Kind::Assert; };
    if (std::any_of(targets_.begin(), targets_.end(), isAssert))
        std::erase_if(targets_, [&](const ir::Property* p) { return !isAssert(p); });

    if (options.enableCoi && !targets_.empty()) {
        pruned_ = CoiPruner(ts).pruneTo(targets_);
        targets_ = pruned_->pruned.checkables();
    }
}

} // namespace formalrnm::smt
