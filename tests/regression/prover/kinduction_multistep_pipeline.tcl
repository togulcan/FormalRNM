# SPDX-License-Identifier: MIT
# Regression 30: Genuine k=3 unbounded proof on a 3-stage mixed-signal pipeline
# (inconclusive at depth 3, PROVEN at depth >= 4) + COI pruning of noisy channel.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir deglitch_3stage.sv]
expect_elab_ok deglitch_3stage -top deglitch_3stage

# Depth 3 checks k=0,1,2 -> bounded PASS (not yet proven)
set res_bounded [prove -engine kinduction -depth 3 -property p_stage2_always_ok]
if {$res_bounded ne "PASS"} {
    error "expected bounded PASS at depth 3 for k=3 pipeline, got '$res_bounded'"
}

# Depth 5 closes induction at exact k=3 -> PROVEN unboundedly!
expect_proven p_stage2_always_ok 5

# Noisy channel still fails at cycle 3 under both BMC and k-induction
expect_fail p_noisy_never_trips 6 bmc
expect_fail p_noisy_never_trips 6 kinduction

regression_done
