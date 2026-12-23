# SPDX-License-Identifier: MIT
# Stress regression: Complex SVA temporal sequences (`##1`, `##2`, `##[1:3]`),
# `$past(x, 1..4)`, `$rose`/`$fell`, mid-trace reset recovery, immediate comb
# assert/assume/cover, vacuity checks, and monitor-inclusive VCD export.

source [file join [file dirname [info script]] .. common.tcl]

read_sv [file join $::designs_dir sva_complex_temporal_stress.sv]
expect_elab_ok sva_complex_temporal_stress -top sva_complex_temporal_stress

# Verify assumptions are consistent and assertions are non-vacuous!
set asum [check_assumes -depth 10]
if {$asum ne "OK"} {
    error "expected consistent assumptions, got '$asum'"
}
set vac [check_vacuity -depth 10]
if {$vac ne "OK"} {
    error "expected all assertions non-vacuous, got '$vac'"
}
puts "  OK (assumes consistent & all assertions non-vacuous)"

set_jobs 4
expect_proven p_past4_req_matches 8
expect_fail p_past4_across_reset_fail 6
expect_proven p_past2_vin_matches 6
expect_proven p_chained_seq_holds 8
expect_proven p_armed_then_fired 6
expect_proven p_window_req_propagates 8
expect_proven p_rose_ack_d1_past_req 6

# Reachable failure + VCD export with `-show_monitors` verifies `__mon_` signals appear in VCD!
set vcd_path [file join [file dirname [info script]] .. .. "sva_temporal_mon_[pid].vcd"]
file delete -force $vcd_path
set r_fail [prove -engine bmc -depth 6 -property p_false_wrong_latency -show_monitors -vcd $vcd_path]
if {$r_fail ne "FAIL"} {
    error "expected FAIL for p_false_wrong_latency, got '$r_fail'"
}
set fh [open $vcd_path r]
set vcd_data [read $fh]
close $fh
file delete -force $vcd_path
if {[string first "__mon_" $vcd_data] < 0} {
    error "expected monitor signals (__mon_) in VCD when -show_monitors is set"
}
puts "  OK (FAIL + monitor VCD + Tcl channel read verified)"

set_show_monitors false
expect_covered c_arm_mode1_fire 8
expect_covered c_ack_d1_falls 8
expect_unreachable c_impossible_mode0_hi 8

regression_done
