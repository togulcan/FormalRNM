// SPDX-License-Identifier: MIT
//
// Unbounded k-Induction verification engine (with cover witness checking).
#pragma once

#include "model_checker.hpp"

namespace formalrnm {

class KInductionEngine final : public ModelChecker {
public:
    Engine engineKind() const override { return Engine::KInduction; }
    BmcReport check(const ir::TransitionSystem& ts, const BmcOptions& options) const override;

private:
    static PropertyResult proveSingleProperty(const ir::TransitionSystem& origTs,
                                              const ir::Property& origProp,
                                              const BmcOptions& options,
                                              std::vector<std::string>& warnings);

    static PropertyResult checkSingleCover(const ir::TransitionSystem& origTs,
                                           const ir::Property& origProp,
                                           const BmcOptions& options,
                                           std::vector<std::string>& warnings);
};

} // namespace formalrnm
