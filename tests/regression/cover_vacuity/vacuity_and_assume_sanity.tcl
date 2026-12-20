# SPDX-License-Identifier: MIT
# Regression 36: Assumption consistency and assertion vacuity checks.

source [file join [file dirname [info script]] .. common.tcl]

# Part 1: Contradictory assumptions caught by check_assumes, check_vacuity, and strict prove.
read [file join $::designs_dir contradictory_assumes.sv]
expect_elab_ok contradictory_assumes -top contradictory_assumes

set ares [check_assumes -depth 5]
if {$ares ne "UNSAT"} {
    error "REGRESSION FAILED: expected UNSAT assumptions, got '$ares'"
}
puts "  OK (check_assumes UNSAT): contradictory_assumes"

set vres [check_vacuity -depth 5]
if {$vres ne "VACUOUS"} {
    error "REGRESSION FAILED: expected VACUOUS report, got '$vres'"
}
puts "  OK (check_vacuity VACUOUS): contradictory_assumes"

set strict_res [prove -engine bmc -depth 5 -strict_vacuity -property p_bogus_claim]
if {$strict_res ne "FAIL"} {
    error "REGRESSION FAILED: expected strict_vacuity to FAIL p_bogus_claim, got '$strict_res'"
}
puts "  OK (strict_vacuity FAIL): p_bogus_claim"

# Part 2: Consistent assumptions with one vacuous and one non-vacuous assertion.
reset
read [file join $::designs_dir uvlo_cover_vacuity.sv]
expect_elab_ok uvlo_cover_vacuity -top uvlo_cover_vacuity

set aok [check_assumes -depth 6]
if {$aok ne "OK"} {
    error "REGRESSION FAILED: expected consistent assumptions (OK), got '$aok'"
}

set vdead [check_vacuity -depth 6 -property p_vacuous_negative_vdd]
if {$vdead ne "VACUOUS"} {
    error "REGRESSION FAILED: expected p_vacuous_negative_vdd to be VACUOUS, got '$vdead'"
}

set vlive [check_vacuity -depth 6 -property p_nonvacuous_trip]
if {$vlive ne "OK"} {
    error "REGRESSION FAILED: expected p_nonvacuous_trip to be OK, got '$vlive'"
}

set_strict_vacuity true
expect_fail p_vacuous_negative_vdd 6 bmc
set_strict_vacuity false
expect_proven p_nonvacuous_trip 6

regression_done
