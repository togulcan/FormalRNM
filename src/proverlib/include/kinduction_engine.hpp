// SPDX-License-Identifier: MIT
//
// Unbounded k-Induction verification engine (with cover witness checking).
#pragma once

#include "model_checker.hpp"

namespace formalrnm {

class KInductionEngine final : public ModelChecker {
public:
    Engine engineKind() const override { return Engine::KInduction; }

protected:
    void run(const ir::TransitionSystem& ts, const Targets& targets, const CheckOptions& options,
             CheckReport& report) const override;
};

} // namespace formalrnm
