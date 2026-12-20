# SPDX-License-Identifier: MIT
# Regression 09: 3-bit ADC quantizer ($rtoi truncation toward zero vs rounding).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir adc_quantizer.sv]
expect_elab_ok adc_quantizer -top adc_quantizer

expect_hold p_zero_bin        3
expect_hold p_full_scale      3
expect_hold p_bin_two         3
expect_fail p_claims_rounding 3

regression_done
