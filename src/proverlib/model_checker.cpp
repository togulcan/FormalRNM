// SPDX-License-Identifier: MIT
#include "model_checker.hpp"

#include "bmc.hpp"
#include "bmc_engine.hpp"
#include "kinduction_engine.hpp"
#include "spacer_engine.hpp"

#include <stdexcept>

namespace formalrnm {

std::unique_ptr<ModelChecker> ModelChecker::create(Engine engine) {
    switch (engine) {
        case Engine::Bmc: return std::make_unique<BmcEngine>();
        case Engine::KInduction: return std::make_unique<KInductionEngine>();
        case Engine::Spacer: return std::make_unique<SpacerEngine>();
    }
    throw std::invalid_argument("unknown verification engine");
}

CheckReport check(const ir::TransitionSystem& ts, const CheckOptions& options) {
    return ModelChecker::create(options.engine)->check(ts, options);
}

CheckReport proveKInduction(const ir::TransitionSystem& ts, const CheckOptions& options) {
    CheckOptions opts = options;
    opts.engine = Engine::KInduction;
    return check(ts, opts);
}

} // namespace formalrnm
