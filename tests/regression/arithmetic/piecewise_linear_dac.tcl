# SPDX-License-Identifier: MIT
# Regression 23: 8-segment piecewise-linear DAC (deep mux chain bounds).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir piecewise_linear_dac.sv]
expect_elab_ok piecewise_linear_dac -top piecewise_linear_dac

expect_hold p_global_range       3
expect_hold p_upper_half_ge_0v5  3
expect_fail p_false_linear_cap   3

regression_done
