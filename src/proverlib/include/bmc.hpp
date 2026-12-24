// SPDX-License-Identifier: MIT
//
// Umbrella header for FormalRNM verification engines (BMC, unbounded
// k-Induction, cover witness generation, and vacuity checking) backed by Z3.
#pragma once

#include "bmc_engine.hpp"
#include "check_options.hpp"
#include "consistency.hpp"
#include "kinduction_engine.hpp"
#include "model_checker.hpp"
#include "report.hpp"
#include "report_formatter.hpp"
#include "spacer_engine.hpp"
#include "vacuity.hpp"

namespace formalrnm {

/// Runs verification (BMC or k-Induction, with optional COI pruning) on all
/// (or selected) assert/cover properties in `ts`.
CheckReport check(const ir::TransitionSystem& ts, const CheckOptions& options = {});

/// Runs unbounded k-Induction directly (convenience wrapper setting `Engine::KInduction`).
CheckReport proveKInduction(const ir::TransitionSystem& ts, const CheckOptions& options = {});

} // namespace formalrnm
