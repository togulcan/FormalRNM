// SPDX-License-Identifier: MIT
//
// Bounded Model Checking (BMC) verification engine.
#pragma once

#include "model_checker.hpp"

namespace formalrnm {

class BmcEngine final : public ModelChecker {
public:
    Engine engineKind() const override { return Engine::Bmc; }
    CheckReport check(const ir::TransitionSystem& ts, const CheckOptions& options) const override;
};

} // namespace formalrnm
