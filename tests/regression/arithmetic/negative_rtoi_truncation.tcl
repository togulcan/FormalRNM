# SPDX-License-Identifier: MIT
# Regression 21: Bipolar ADC testing negative $rtoi() truncation toward zero (not floor).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir bipolar_adc.sv]
expect_elab_ok bipolar_adc -top bipolar_adc

expect_hold p_deadzone_around_zero      3
expect_hold p_neg_truncates_toward_zero 3
expect_fail p_wrong_floor_semantics     3

regression_done
