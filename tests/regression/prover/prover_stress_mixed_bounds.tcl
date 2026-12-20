# SPDX-License-Identifier: MIT
# Stress Regression: 64-bit signed/unsigned wraparound, exact prime-denominator
# rational accumulation (131/231), parallel NBA swap semantics, and 16-channel
# COI pruning stress.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir prover_stress_mixed_bounds.sv]
expect_elab_ok prover_stress_mixed_bounds -top prover_stress_mixed_bounds

expect_proven p_u64_max_wrap 4
expect_proven p_s64_max_wrap 4
expect_fail p_s64_inc_monotonic_fail 2 bmc
expect_proven p_exact_prime_rat_accum 4
expect_proven p_nba_swap_sum_inv 4
expect_proven p_nba_swap_orbit_inv 4
expect_proven p_nba_swap_period2 6
expect_hold p_nba_pre_diff_mag 10
expect_fail p_nba_swap_stuck_fail 4 bmc
expect_fail p_aux15_no_alarm_fail 8 bmc
expect_covered c_rat_step6 10 bmc
expect_covered c_aux15_alarm 8 bmc

regression_done
