# SPDX-License-Identifier: MIT
# Regression 06: Hierarchical multi-rail PMIC (module flattening + param overrides).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::examples_dir hierarchical_pmic.sv]
expect_elab_ok hierarchical_pmic -top hierarchical_pmic

expect_hold p_both_ok_clears_alert        6
expect_fail p_vcore_never_trips_above_0v8 6

regression_done
