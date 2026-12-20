# SPDX-License-Identifier: MIT
# Regression 05: Window supervisor (UV/OV comparators, $rtoi, sticky fault latch).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::examples_dir window_supervisor.sv]
expect_elab_ok window_supervisor -top window_supervisor

expect_hold p_no_simultaneous_uv_ov    8
expect_hold p_fault_implies_latch_next 8
expect_fail p_no_fault_in_nominal      8

regression_done
