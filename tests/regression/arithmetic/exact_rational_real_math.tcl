# SPDX-License-Identifier: MIT
# Regression 19: Exact rational arithmetic (0.1 + 0.2 == 0.3, dense reals disprover).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir rational_divider.sv]
expect_elab_ok rational_divider -top rational_divider

expect_hold p_exact_partition    3
expect_hold p_decimal_identity   3
expect_fail p_false_gap_above_1v 3

regression_done
