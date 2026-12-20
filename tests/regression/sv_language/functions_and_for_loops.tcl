# SPDX-License-Identifier: MIT
# Regression 42: User-defined functions with early/implicit return, static
# `for` loops over unpacked real arrays, `repeat` loops, and k-Induction proofs.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir functions_and_for_loops.sv]
expect_elab_ok functions_and_for_loops -top functions_and_for_loops

expect_proven p_avg_in_range 4
expect_proven p_max_err_bound 4
expect_proven p_rep_tag_is_4 4
expect_fail p_avg_below_2_fail 4 bmc
expect_covered c_all_valid 4 bmc

regression_done
