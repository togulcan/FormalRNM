# SPDX-License-Identifier: MIT
# Stress regression: 16-property mixed-signal design under parallel worker counts
# (jobs = 1, 4, 8, 0), 4-state simple-path k-Induction vs -no_simple_path, vacuity,
# covers, and solver rlimit -> UNKNOWN.

source [file join [file dirname [info script]] .. common.tcl]

read_sv [file join $::designs_dir prover_parallel_simplepath_stress.sv]
expect_elab_ok prover_parallel_simplepath_stress -top prover_parallel_simplepath_stress

# 1. Without simple-path, 4-state unreachable cycle prevents plain k-Induction from closing.
set res_plain [prove -engine kinduction -depth 8 -no_simple_path -property p_fsm_never_8]
if {$res_plain ne "PASS"} {
    error "expected PASS for p_fsm_never_8 without simple-path, got '$res_plain'"
}
puts "  OK (PASS without simple-path): p_fsm_never_8"

# 2. With simple-path enabled, both pure BV and coupled Real+BV invariants PROVE unboundedly!
set_simple_path true
expect_proven p_fsm_never_8 8
expect_proven p_vfilt_bounded 8
expect_proven p_fsm_and_vfilt 8

# 3. Parallel stress across all 16 properties with jobs = 1, 4, 8, and 0 (auto).
clear_property
foreach j {1 4 8 0} {
    set r_bmc [prove -engine bmc -depth 8 -jobs $j]
    if {$r_bmc ne "FAIL"} {
        error "expected overall FAIL across 16 mixed properties (bmc, jobs=$j), got '$r_bmc'"
    }
    set r_kind [prove -engine kinduction -depth 8 -jobs $j]
    if {$r_kind ne "FAIL"} {
        error "expected overall FAIL across 16 mixed properties (kinduction, jobs=$j), got '$r_kind'"
    }
}
puts "  OK (16-property parallel sweep jobs=1,4,8,0 consistent)"

# 4. Individual cover + failure + strict-vacuity checks under parallel jobs=4.
set_jobs 4
expect_fail p_fail_at_2 8 bmc
expect_fail p_fail_at_4 8 bmc
expect_fail p_fail_at_6 8 kinduction
expect_covered c_fsm_1 8
expect_covered c_cnt_5 8
expect_covered c_vfilt_high 8
expect_unreachable c_unreach_fsm8 8
expect_unreachable c_unreach_vfilt 8

set r_vac [prove -engine bmc -depth 6 -strict_vacuity -property p_vacuous_dead]
if {$r_vac ne "FAIL"} {
    error "expected FAIL under strict_vacuity for p_vacuous_dead, got '$r_vac'"
}
set_strict_vacuity false

# 5. Solver rlimit=1 returns UNKNOWN cleanly on both engines.
foreach eng {bmc kinduction} {
    set r_unk [prove -engine $eng -depth 6 -rlimit 1 -property p_fail_at_6]
    if {$r_unk ne "UNKNOWN"} {
        error "expected UNKNOWN for $eng with rlimit=1, got '$r_unk'"
    }
}
set_rlimit 0
puts "  OK (rlimit=1 -> UNKNOWN on bmc and kinduction)"

regression_done
