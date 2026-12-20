# SPDX-License-Identifier: MIT
# Regression 15: Multi-channel monitor built with generate-for and generate-if.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir generate_channel_mon.sv]
expect_elab_ok generate_channel_mon -top generate_channel_mon

expect_hold p_or_reduction   4
expect_hold p_all_healthy_ok 4
expect_fail p_no_fault_ever  4

regression_done
