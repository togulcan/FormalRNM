# SPDX-License-Identifier: MIT
# Regression: Spacer engine proves non-inductive properties and finds traces beyond `-depth`.

source [file join [file dirname [info script]] .. common.tcl]

frnm::read [file join $::designs_dir spacer_invariants.sv]
expect_elab_ok spacer_invariants -top spacer_invariants

proc expect_spacer {prop expected {depth 3}} {
    set res [prove -engine spacer -depth $depth -property $prop]
    if {$res ne $expected} {
        error "REGRESSION FAILED: Spacer on '$prop': expected $expected, got $res"
    }
    puts "  OK (spacer $expected): $prop"
}

expect_hold p_ramp_limit 6
set res [prove -engine kinduction -depth 6 -property p_ramp_limit]
if {$res ne "PASS"} { error "p_ramp_limit is expected to be out of reach for k-induction: $res" }

expect_spacer p_ramp_limit PROVEN
expect_spacer p_common_mode PROVEN
expect_spacer p_ramp_below_1v_fail FAIL
expect_spacer c_ramp_top COVERED
expect_spacer c_ramp_above UNREACHABLE

# Deep violations in existing designs, far beyond the requested depth.
reset
frnm::read [file join $::designs_dir wrapping_counter.sv]
elaborate
expect_spacer p_never_wraps FAIL
reset
frnm::read [file join $::examples_dir dac_ramp_checker.sv]
elaborate
expect_spacer p_never_exceeds_1v2 FAIL

# Multi-clock: any number of ticks may separate two clk edges, so this is not k-inductive.
reset
frnm::read [file join $::designs_dir multiclock derived_clock_events.sv]
set_multiclock 1
elaborate
expect_spacer p_div_toggles PROVEN

# Z3 before 5.0.0 crashed on this proof (Z3 PR #10123).
reset
frnm::read [file join $::designs_dir multiclock pulse_parity.sv]
set_multiclock 1
elaborate
expect_spacer a_one_in_flight PROVEN

regression_done
