# SPDX-License-Identifier: MIT
# Regression 11: Discrete-time RC low-pass filter (convex bounds + exact step depth).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir rc_lowpass.sv]
expect_elab_ok rc_lowpass -top rc_lowpass

expect_hold p_convex_bounds 8

# Max at cycle 3 is 0.578125 <= 0.60 (HOLDS at depth 4); cycle 4 hits 0.68359375 (FAILS at depth 5).
expect_hold p_below_0v60    4
expect_fail p_below_0v60    5

regression_done
