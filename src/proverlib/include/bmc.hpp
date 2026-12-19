// SPDX-License-Identifier: MIT
//
// Umbrella header for FormalRNM verification engines (BMC and unbounded
// k-Induction) backed by Z3 (QF_BV + QF_LRA + QF_LIRA).
#pragma once

#include "bmc_engine.hpp"
#include "kinduction_engine.hpp"
#include "model_checker.hpp"
#include "report.hpp"
#include "report_formatter.hpp"

namespace formalrnm {

/// Runs verification (BMC or k-Induction, with optional COI pruning) on all
/// (or selected) assertions in `ts`.
BmcReport check(const ir::TransitionSystem& ts, const BmcOptions& options = {});

/// Runs unbounded k-Induction directly (convenience wrapper setting `Engine::KInduction`).
BmcReport proveKInduction(const ir::TransitionSystem& ts, const BmcOptions& options = {});

} // namespace formalrnm
