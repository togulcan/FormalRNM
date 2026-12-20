# SPDX-License-Identifier: MIT
# Stress Regression: Mid-flight disable iff, 3-tick $past(v, 3) history guard,
# ##0 / ##[0:2] / |=> ##0 zero-delay corners, ##[2:5] deep overlapping window,
# and ($rose ##1 $stable ##1 $fell) chained sequence antecedents.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir sva_disable_and_overlap_stress.sv]
expect_elab_ok sva_disable_and_overlap_stress -top sva_disable_and_overlap_stress

expect_hold p_delay3_with_reset 10
expect_proven p_zero_delay 4
expect_hold p_zero_to_2 10
expect_hold p_nonov_zero 10
expect_hold p_past3_ramp_delta 10
expect_hold p_deep_window_pass 12
expect_fail p_deep_overlap_bug_fail 10 bmc
expect_hold p_pulse2_seq_pass 10
expect_covered c_pulse2_seq 10 bmc

regression_done
