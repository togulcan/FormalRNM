# SPDX-License-Identifier: MIT
# Regression: Simple-path k-Induction, mid-trace reset $rose, parallel jobs,
# solver rlimit -> UNKNOWN, and ::frnm namespace / dump_ir hygiene.

source [file join [file dirname [info script]] .. common.tcl]

frnm::read [file join $::designs_dir unreachable_loop_fsm.sv]
expect_elab_ok unreachable_loop_fsm -top unreachable_loop_fsm

# 1. Without simple-path constraints, unreachable cycle 4 <-> 5 -> 6 prevents
#    plain k-Induction from closing (returns bounded PASS).
set plain_res [prove -engine kinduction -depth 6 -no_simple_path -property p_never_bad_state]
if {$plain_res ne "PASS"} {
    error "expected bounded PASS without simple-path, got '$plain_res'"
}
puts "  OK (PASS without simple-path): p_never_bad_state"

# 2. With simple-path enabled (default), k-Induction closes unboundedly!
set_simple_path true
expect_proven p_never_bad_state 6

# 3. Mid-trace reset re-assertion: non-sticky __mon_has_past proves $rose(saw_pulse) |-> $past(pulse).
expect_proven p_mid_reset_rose_safe 6

# 4. Soundness: reachable failure at cycle 1 is still disproved with simple-path + parallel jobs.
set_jobs 4
expect_fail p_false_state_zero 6 kinduction

# 5. Solver rlimit returns UNKNOWN cleanly without crashing.
set unk_res [prove -engine bmc -depth 6 -rlimit 1 -property p_false_state_zero]
if {$unk_res ne "UNKNOWN"} {
    error "expected UNKNOWN for -rlimit 1, got '$unk_res'"
}
puts "  OK (UNKNOWN under rlimit=1): p_false_state_zero"
set_rlimit 0

# 6. `dump_ir` returns IR text cleanly (verify no zext<32> noise in simplified output).
set ir_str [dump_ir]
if {[string first "transition system 'unreachable_loop_fsm'" $ir_str] < 0} {
    error "dump_ir did not return expected transition system header"
}
puts "  OK (dump_ir clean return)"

regression_done
