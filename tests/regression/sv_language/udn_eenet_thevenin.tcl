# SPDX-License-Identifier: MIT
# Regression: Package-defined Cadence-style `EEnet` struct nettype with
# Norton/Thevenin parallel resolution across 2-level `inout` hierarchy,
# EEnet arrays, high-Z load switching, and built-in `wand`.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir udn_eenet_thevenin.sv]
expect_elab_ok udn_eenet_thevenin -top udn_eenet_thevenin

expect_proven p_open_load 4
expect_proven p_loaded_divider 4
expect_proven p_inout_readback 4
expect_proven p_rail0_divider 4
expect_proven p_wand_exact 4
expect_fail p_always_above_2v_fail 4 bmc
expect_covered c_loaded_state 4 bmc

regression_done
