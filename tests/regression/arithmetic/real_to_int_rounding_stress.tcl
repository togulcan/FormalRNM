# SPDX-License-Identifier: MIT
# Stress Regression: IEEE 1800 `$rtoi` truncation toward zero vs implicit real-to-int
# half-away-from-zero rounding across negative, positive, sub-unit, half-integer,
# and signed 8-bit wraparound boundaries.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir real_to_int_rounding_stress.sv]
expect_elab_ok real_to_int_rounding_stress -top real_to_int_rounding_stress

expect_proven p_neg_nonhalf 4
expect_proven p_neg_half 4
expect_proven p_pos_half 4
expect_proven p_neg_half_unit 4
expect_proven p_pos_half_unit 4
expect_proven p_near_zero_deadzone 4
expect_proven p_s8_wrap_at_128 4
expect_fail p_trunc_eq_round_fail 2 bmc
expect_covered c_neg_round_diff 2 bmc

regression_done
