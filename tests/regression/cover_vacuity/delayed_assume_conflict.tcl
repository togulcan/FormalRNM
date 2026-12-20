# SPDX-License-Identifier: MIT
# Regression 38: Delayed assumption conflict detection (consistent for cycles 0..2,
# UNSAT at exact cycle 3).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir delayed_assume_conflict.sv]
expect_elab_ok delayed_assume_conflict -top delayed_assume_conflict

if {[check_assumes -depth 3] ne "OK"} {
    error "expected assumptions consistent up to depth 3 (cycles 0..2)"
}
if {[check_assumes -depth 5] ne "UNSAT"} {
    error "expected assumptions to conflict by depth 5 (at cycle 3)"
}
if {[check_vacuity -depth 5] ne "VACUOUS"} {
    error "expected check_vacuity to report VACUOUS at depth 5"
}

set_strict_vacuity true
expect_fail p_cap_under_2v 5 bmc
expect_fail p_cap_under_2v 5 kinduction
set_strict_vacuity false
expect_hold p_cap_under_2v 5

regression_done
