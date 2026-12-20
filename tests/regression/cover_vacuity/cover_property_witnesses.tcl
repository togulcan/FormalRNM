# SPDX-License-Identifier: MIT
# Regression 35: SVA cover property witnesses (reachable, non-vacuous
# implication covers, unreachable covers, and VCD export).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir uvlo_cover_vacuity.sv]
expect_elab_ok uvlo_cover_vacuity -top uvlo_cover_vacuity

expect_covered c_uvlo_trips 6 bmc
expect_covered c_uvlo_trips 6 kinduction
expect_covered c_trip_low_vdd 6 bmc
expect_unreachable c_cnt_reaches_3 6 bmc
expect_unreachable c_cnt_reaches_3 6 kinduction
expect_unreachable c_impossible_overvolt 6 bmc

# Export witness VCD for the reachable cover property
expect_covered c_uvlo_trips 6 bmc
set vcd_path [file join [file dirname [info script]] tmp_cover_witness.vcd]
set written [write_vcd $vcd_path -property c_uvlo_trips]
if {!$written || ![file exists $vcd_path]} {
    error "REGRESSION FAILED: expected witness VCD for c_uvlo_trips"
}
file delete -force $vcd_path

regression_done
