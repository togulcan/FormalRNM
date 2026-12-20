# SPDX-License-Identifier: MIT
# Regression 04: First-order discrete-time linear LDO regulator with load droop.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::examples_dir ldo_regulator.sv]
expect_elab_ok ldo_regulator -top ldo_regulator

expect_hold p_vout_bounded_high   8
expect_hold p_disabled_no_pgood   8
expect_fail p_always_pgood_when_en 8

regression_done
