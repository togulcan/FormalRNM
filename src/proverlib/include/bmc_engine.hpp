// SPDX-License-Identifier: MIT
//
// Bounded Model Checking (BMC) verification engine.
#pragma once

#include "model_checker.hpp"

namespace formalrnm {

class BmcEngine : public ModelChecker {
public:
    Engine engineKind() const override { return Engine::Bmc; }

protected:
    void run(const ir::TransitionSystem& ts, const Targets& targets, const CheckOptions& options,
             CheckReport& report) const override;
    bool checksAssumptions(const ir::TransitionSystem& ts,
                           const CheckOptions& options) const override;

private:
    /// Searches all properties in one unrolling of the complete design.
    void runShared(const ir::TransitionSystem& ts, const Targets& targets,
                   const CheckOptions& options, CheckReport& report) const;
};

} // namespace formalrnm
