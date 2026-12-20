# SPDX-License-Identifier: MIT
# Regression 26: H-bridge shoot-through safety, dead-time, and analog OCP blanking.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir hbridge_deadtime.sv]
expect_elab_ok hbridge_deadtime -top hbridge_deadtime

expect_hold p_no_shoot_through  10
expect_hold p_ocp_blanks_gates  10
expect_hold p_deadtime_lo_to_hi 10
expect_fail p_zero_latency_hi   10

regression_done
