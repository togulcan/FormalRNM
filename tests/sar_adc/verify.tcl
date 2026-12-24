# SPDX-License-Identifier: MIT
# 8-bit successive approximation ADC. The comparator decides on the falling clock edge, so this needs
# multi-clock mode, in which one clock cycle takes two ticks. A conversion ends at tick 27.

source [file join [file dirname [info script]] .. regression common.tcl]
set dir [file dirname [file normalize [info script]]]

read_sv $dir/rtl/sar_adc_top.sv $dir/rtl/sar_analog_rnm.sv $dir/rtl/sar_logic.v $dir/checks.sv
set_multiclock 1
expect_elab_ok sar_adc_top -top sar_adc_top
foreach p {a_hold a_not_above a_within_lsb} { expect_hold $p 28 }
expect_hold a_done_pulse 30
expect_covered c_mid_scale 28

# An offset of 50 mV (10 LSB) in the comparator must break the accuracy.
expect_elab_ok sar_adc_top -top sar_adc_top -param OFFSET=0.05
expect_fail a_not_above 28

regression_done
