# SPDX-License-Identifier: MIT
# Regression 13: Thermal shutdown with 3-cycle debounce counter and cooldown hysteresis.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir thermal_shutdown.sv]
expect_elab_ok thermal_shutdown -top thermal_shutdown

expect_hold p_debounced_first_cycle  8
expect_hold p_third_hot_cycle_trips  8
expect_hold p_cooldown_clears        8
expect_fail p_never_trips_below_125c 8

regression_done
