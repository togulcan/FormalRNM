# SPDX-License-Identifier: MIT
# Regression 27: Combined analog brownout detector + 4-cycle digital watchdog.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir brownout_watchdog.sv]
expect_elab_ok brownout_watchdog -top brownout_watchdog

expect_hold p_brownout_overrides_kick 10
expect_hold p_wdt_timeout_resets      10
expect_fail p_kick_prevents_reset     10

regression_done
