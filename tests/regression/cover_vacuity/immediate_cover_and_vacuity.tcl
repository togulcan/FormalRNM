# SPDX-License-Identifier: MIT
# Regression 39: Guarded immediate cover and assert statements inside always_comb.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir immediate_cover_and_vacuity.sv]
expect_elab_ok immediate_cover_and_vacuity -top immediate_cover_and_vacuity

expect_covered c_boost_high 3 bmc
expect_unreachable c_blocked_mode3 3 bmc

if {[check_vacuity -depth 3 -property p_boost_bounded] ne "OK"} {
    error "expected p_boost_bounded to be OK (reachable)"
}
if {[check_vacuity -depth 3 -property p_blocked_mode3] ne "VACUOUS"} {
    error "expected p_blocked_mode3 to be VACUOUS (mode == 3 assumed out)"
}

set_strict_vacuity true
expect_proven p_boost_bounded 3
expect_fail p_blocked_mode3 3 bmc
set_strict_vacuity false
expect_hold p_blocked_mode3 3

regression_done
