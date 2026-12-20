// SPDX-License-Identifier: MIT
//
// Unbounded k-Induction verification engine (with cover witness checking).
#pragma once

#include "model_checker.hpp"

namespace formalrnm {

class KInductionEngine final : public ModelChecker {
public:
    Engine engineKind() const override { return Engine::KInduction; }
    CheckReport check(const ir::TransitionSystem& ts, const CheckOptions& options) const override;

private:
    static PropertyResult proveSingleProperty(const ir::TransitionSystem& origTs,
                                              const ir::Property& origProp,
                                              const CheckOptions& options);
};

} // namespace formalrnm
