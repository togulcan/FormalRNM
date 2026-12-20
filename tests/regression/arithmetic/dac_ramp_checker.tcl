# SPDX-License-Identifier: MIT
# Regression 03: 4-bit DAC ramp checker ($itor bridge + depth-dependent failure).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::examples_dir dac_ramp_checker.sv]
expect_elab_ok dac_ramp_checker -top dac_ramp_checker

expect_hold p_vout_in_range               16
expect_hold p_over_1v_implies_code_ge_10  16

# Counter starts at 0 -> reaches code 12 (vout=1.25 V) at cycle 12.
expect_hold p_never_exceeds_1v2           12
expect_fail p_never_exceeds_1v2           15

regression_done
