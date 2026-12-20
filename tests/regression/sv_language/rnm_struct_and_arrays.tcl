# SPDX-License-Identifier: MIT
# Regression 43: Unpacked ee_net_t structs, packed status_t struct, struct arrays,
# submodule struct ports, assignment patterns, and `for` loop fault aggregation.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir rnm_struct_and_arrays.sv]
expect_elab_ok rnm_struct_and_arrays -top rnm_struct_and_arrays

expect_proven p_rails_clamped 4
expect_proven p_ok_implies_zero_code 4
expect_fail p_always_ok_fail 4 bmc

expect_covered c_all_ok 4 bmc
expect_covered c_dual_fault 4 bmc

regression_done
