# SPDX-License-Identifier: MIT
# Regression: Multi-driver `wrealavg` and `wrealsum` user-defined nettypes
# with `foreach`, `.size()`, net initializers, and `inout` ports.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir udn_wreal_bus.sv]
expect_elab_ok udn_wreal_bus -top udn_wreal_bus

expect_proven p_avg_exact 4
expect_proven p_sum_exact 4
expect_proven p_observer_matches 4
expect_proven p_bias_init 4
expect_proven p_i_bound 4
expect_fail p_v_below_2v5_fail 4 bmc
expect_covered c_over_2v_hit 4 bmc

regression_done
