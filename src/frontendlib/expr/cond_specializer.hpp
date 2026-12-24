// SPDX-License-Identifier: MIT
//
// Simplifies expressions under the assumption that a branch condition holds.
#pragma once

#include "env.hpp"
#include "transition_system.hpp"

namespace formalrnm::frontend {

/// Rewrites all values in `env` assuming `cond == assumedVal`, which prunes dead ITE branches
/// (e.g. `1.0 / 0.0` inside `if (drv[k].R > 0.0)`) before Real arithmetic is built on them.
void specializeUnderCond(const ir::TransitionSystem& ts, Env& env, const ir::ExprPtr& cond,
                         bool assumedVal);

} // namespace formalrnm::frontend
