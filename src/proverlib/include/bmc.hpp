// SPDX-License-Identifier: MIT
//
// Umbrella header for FormalRNM verification engines (BMC, unbounded
// k-Induction, cover witness generation, and vacuity checking) backed by Z3.
#pragma once

#include "bmc_engine.hpp"
#include "kinduction_engine.hpp"
#include "model_checker.hpp"
#include "report.hpp"
#include "report_formatter.hpp"
#include "vacuity.hpp"

namespace formalrnm {

/// Runs verification (BMC or k-Induction, with optional COI pruning) on all
/// (or selected) assert/cover properties in `ts`.
BmcReport check(const ir::TransitionSystem& ts, const BmcOptions& options = {});

/// Runs unbounded k-Induction directly (convenience wrapper setting `Engine::KInduction`).
BmcReport proveKInduction(const ir::TransitionSystem& ts, const BmcOptions& options = {});

} // namespace formalrnm
