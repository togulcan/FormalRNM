# SPDX-License-Identifier: MIT
# Regression 37: Soft-start ramp cover timing boundaries, $past cover,
# |=> cover, and delayed-trigger k-Induction non-vacuity check.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir softstart_sequencer.sv]
expect_elab_ok softstart_sequencer -top softstart_sequencer

# pgood first asserts at cycle 5 -> unreachable at depth 5 (cycles 0..4), covered at depth 8.
expect_unreachable c_reaches_pgood 5 bmc
expect_covered c_reaches_pgood 8 bmc
expect_covered c_reaches_pgood 8 kinduction

expect_covered c_ramp_slew_past 6 bmc
expect_covered c_en_to_pgood_next 8 bmc

expect_proven p_vrail_never_overshoots 4

# Delayed trigger check: vacuous at depth 5, non-vacuous + PROVEN at depth 8!
if {[check_vacuity -depth 5 -property p_pgood_only_when_high] ne "VACUOUS"} {
    error "expected p_pgood_only_when_high to be VACUOUS at depth 5"
}
if {[check_vacuity -depth 8 -property p_pgood_only_when_high] ne "OK"} {
    error "expected p_pgood_only_when_high to be OK (triggered at cycle 5) at depth 8"
}
set_strict_vacuity true
expect_proven p_pgood_only_when_high 8
set_strict_vacuity false

regression_done
