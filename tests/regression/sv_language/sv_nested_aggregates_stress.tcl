# SPDX-License-Identifier: MIT
# Stress Regression: Bounded recursive functions, loop constant-branch short-circuiting,
# 2D `foreach`, nested packed/unpacked structs+arrays with compound ops & slices,
# and mixed implicit return + early `return` inside `case` and `for`.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir sv_nested_aggregates_stress.sv]
expect_elab_ok sv_nested_aggregates_stress -top sv_nested_aggregates_stress

expect_proven p_fact5_exact 4
expect_proven p_pow2_scale_exact 4
expect_proven p_telescoping_diff 4
expect_proven p_prefix_sum_exact 4
expect_proven p_hi_prev_cnt_bound 4
expect_proven p_mat_2d_sum 4
expect_proven p_nested_compound_ops 4
expect_proven p_fn_mode2_implicit 4
expect_proven p_fn_mode3_default 4
expect_proven p_fn_mode0_early_ret 4
expect_proven p_fn_mode0_fallthrough 4
expect_fail p_gain_le_6_fail 4 bmc
expect_covered c_early_ret_iter2 4 bmc

regression_done
