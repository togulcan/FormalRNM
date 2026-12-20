# SPDX-License-Identifier: MIT
# Regression 25: 3-bit Binary-Search SAR ADC (exact 1-LSB quantization proof).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir sar_step_logic.sv]
expect_elab_ok sar_step_logic -top sar_step_logic

expect_hold p_sar_exact_1lsb      8
expect_hold p_done_after_step3    8
expect_fail p_sar_impossible_0v20 8

regression_done
