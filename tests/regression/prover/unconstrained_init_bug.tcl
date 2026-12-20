# SPDX-License-Identifier: MIT
# Regression 28: Unreset state register must be treated as free (disprover catches cycle-0 bug).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir missing_reset_reg.sv]
expect_elab_ok missing_reset_reg -top missing_reset_reg

expect_hold p_safe_stays_zero      5
expect_fail p_unreset_assumed_zero 5

regression_done
