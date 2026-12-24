// SPDX-License-Identifier: MIT
//
// What an export is about: a transition system and the properties to check in it.
#pragma once

#include "coi.hpp"
#include "smt_exporter.hpp"
#include "transition_system.hpp"

#include <optional>
#include <vector>

namespace formalrnm::smt {

/// Resolves the export options against a transition system and prunes it if requested.
class ExportProblem {
public:
    ExportProblem(const ir::TransitionSystem& ts, const SmtExportOptions& options);

    /// The system to export; a pruned copy if cone-of-influence pruning is enabled.
    const ir::TransitionSystem& ts() const { return pruned_ ? pruned_->pruned : original_; }
    /// The asserts to refute, or the covers to reach. Never both: one export asks one question.
    const std::vector<const ir::Property*>& targets() const { return targets_; }
    bool checkingCovers() const {
        return !targets_.empty() && targets_[0]->kind == ir::Property::Kind::Cover;
    }

private:
    const ir::TransitionSystem& original_;
    std::optional<CoiResult> pruned_;
    std::vector<const ir::Property*> targets_;
};

} // namespace formalrnm::smt
