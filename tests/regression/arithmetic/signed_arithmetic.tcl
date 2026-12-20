# SPDX-License-Identifier: MIT
# Regression 08: Signed bit-vector arithmetic, arithmetic right shift, and signed $itor.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir signed_gain_ctrl.sv]
expect_elab_ok signed_gain_ctrl -top signed_gain_ctrl

expect_hold p_vout_bounds          3
expect_hold p_neg_matches_sign_bit 3
expect_hold p_ashr_preserves_neg   3
expect_fail p_wrong_lower_bound    3

regression_done
