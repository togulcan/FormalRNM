# SPDX-License-Identifier: MIT
# Regression 32: Non-inductive reachable safety invariant under k-Induction.
# Verifies k-Induction cleanly falls back to bounded PASS (never falsely FAILs)
# on properties that require stronger auxiliary reachability invariants, while
# still proving inductive siblings and disproving false claims.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir sar_step_logic.sv]
expect_elab_ok sar_step_logic -top sar_step_logic

# p_done_after_step3 is 1-inductive -> PROVEN unboundedly!
expect_proven p_done_after_step3 5

# p_sar_exact_1lsb requires k=4 (the full 4-cycle SAR conversion window):
#   - at max_depth=3, k-Induction is inconclusive and must fall back cleanly to PASS (never FAIL!)
#   - at max_depth=5, k-Induction proves the 1-LSB quantization bound unboundedly at k=4!
set res_k3 [prove -engine kinduction -depth 3 -property p_sar_exact_1lsb]
if {$res_k3 ne "PASS"} {
    error "expected bounded PASS fallback for p_sar_exact_1lsb at depth 3, got '$res_k3'"
}
puts "  OK (PASS fallback at depth=3): p_sar_exact_1lsb"

expect_proven p_sar_exact_1lsb 5

# False claim must still be disproved cleanly under k-Induction!
expect_fail p_sar_impossible_0v20 6 kinduction

regression_done
