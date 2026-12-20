# SPDX-License-Identifier: MIT
# Regression 02: UVLO monitor parameter sweep across V_OFFSET values.

source [file join [file dirname [info script]] .. common.tcl]

foreach offset {0.00 0.02 0.05} {
    reset
    read [file join $::examples_dir uvlo_monitor.sv]
    expect_elab_ok uvlo_monitor -top uvlo_monitor -param V_OFFSET=$offset

    # Core digital deglitcher and hysteresis safety invariants hold for all offsets >= 0.
    expect_hold p_reset_when_low   10
    expect_hold p_hysteresis_holds 10
}

regression_done
