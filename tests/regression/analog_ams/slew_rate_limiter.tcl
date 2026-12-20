# SPDX-License-Identifier: MIT
# Regression 10: Discrete-time analog slew-rate limiter with $past().

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir slew_rate_limiter.sv]
expect_elab_ok slew_rate_limiter -top slew_rate_limiter

expect_hold p_slew_respected   8
expect_hold p_within_rails     8
expect_fail p_instant_tracking 8

regression_done
