# SPDX-License-Identifier: MIT
# Regression 45: Aggregate localparam LUTs/structs, early return inside `for` loops,
# descending bit-reversal loops, standalone `a ##1 b` assertions, and multi-step
# sequence antecedents & consequents.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir sva_sequences_and_luts.sv]
expect_elab_ok sva_sequences_and_luts -top sva_sequences_and_luts

expect_proven p_weighted_bounds 4
expect_proven p_nom_v_exact 4
expect_proven p_first_over_idx1 4
expect_proven p_prefix_sum_early_stop 4
expect_proven p_prefix_sum_second_stop 4
expect_proven p_bit_reverse 4
expect_proven p_standalone_seq_pass 4

expect_hold p_chain_consequent_pass 8
expect_hold p_seq_antecedent_pass 8
expect_fail p_first_over_nonneg_fail 4 bmc
expect_covered c_early_stop_hit 4 bmc

regression_done
