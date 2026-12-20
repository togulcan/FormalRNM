# SPDX-License-Identifier: MIT
# Regression: Reset semantics and Wave-1 soundness probes.
#   1. Verifies `if (first) q <= 5;` inside `always_ff @(posedge clk)` is NOT
#      mistaken for a reset by name ("rst" substring bug fixed) -> `p_first_not_assumed` FAILS.
#   2. Verifies structural async reset (`always_ff @(posedge clk or negedge rst_n)`) is
#      automatically inferred -> `ldo_regulator::p_vout_bounded_high` is PROVEN without set_reset.
#   3. Verifies `set_reset -none` disables async-reset auto-inference (unconstrained power-up ->
#      FAIL at t=0), and `clear_reset` / `set_reset rst_n -active_low` restores the proof.

source [file join [file dirname [info script]] .. common.tcl]

# 1. `first` must NEVER be detected as a reset (always_ff @(posedge clk) has no async reset edge).
read [file join $::designs_dir first_not_reset.sv]
expect_elab_ok first_not_reset -top first_not_reset
expect_proven p_first_loads_5 4
expect_fail p_assumes_q_starts_at_5_fail 4 bmc
expect_covered c_first_then_custom 4

# 2. Structural async reset is inferred automatically without `set_reset`!
reset
read [file join $::examples_dir ldo_regulator.sv]
expect_elab_ok ldo_regulator -top ldo_regulator
expect_proven p_vout_bounded_high 5

# 3. `set_reset -none` disables async-reset auto-inference -> `vout` starts unconstrained -> FAIL!
set_reset -none
expect_fail p_vout_bounded_high 3 bmc

# 4. `clear_reset` restores structural auto-inference -> PROVEN again!
clear_reset
expect_proven p_vout_bounded_high 5

regression_done
