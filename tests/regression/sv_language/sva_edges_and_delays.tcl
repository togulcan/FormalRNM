# SPDX-License-Identifier: MIT
# Regression 41: Verify SVA $rose, $fell, $stable, $changed, ##N, and ##[m:n].

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir sva_edges_and_delays.sv]
expect_elab_ok sva_edges_and_delays -top sva_edges_and_delays

expect_hold p_fixed_delay_pass 8
expect_fail p_window_without_hold_fail 8 bmc
expect_hold p_pgood_rise_needs_raw_ok 8
expect_hold p_pgood_fall_needs_raw_drop 8
expect_hold p_stable_low_stays_low 8
expect_fail p_vin_change_forces_pgood_fail 8 bmc

expect_covered c_rise_to_pgood 8 bmc
expect_covered c_pgood_fall 10 bmc

regression_done
