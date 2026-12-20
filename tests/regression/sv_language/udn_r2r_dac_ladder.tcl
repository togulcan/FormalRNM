# SPDX-License-Identifier: MIT
# Stress Regression: 6-driver binary-weighted EEnet DAC via generate loop,
# 3-level inout readback, 100% high-Z fallback, undriven inout port, and $past.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir udn_r2r_dac_ladder.sv]
expect_elab_ok udn_r2r_dac_ladder -top udn_r2r_dac_ladder

expect_proven p_exact_transfer 4
expect_proven p_highz_fallback 4
expect_proven p_3level_inout_readback 4
expect_proven p_ext_ref_in_range 4
expect_proven p_monotonic_step 4
expect_fail p_below_0v2_fail 8 bmc
expect_covered c_highz_to_active 8 bmc

regression_done
