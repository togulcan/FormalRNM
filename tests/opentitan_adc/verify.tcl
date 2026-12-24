# SPDX-License-Identifier: MIT
# Dual-channel ADC of the OpenTitan Earl Grey chip.

source [file join [file dirname [info script]] .. regression common.tcl]
set dir [file dirname [file normalize [info script]]]

read_sv -incdir $dir/rtl -define ANALOGSIM $dir/ast_pkg.sv $dir/rtl/adc.sv $dir/rtl/adc_ana.sv \
    $dir/checks.sv
expect_elab_ok adc -top adc

# OpenTitan's own assertions. Its third one, ChannelStableOnAdcEn_A, is a rule for the user of the
# ADC, so it is checked in opentitan_adc_ctrl, together with OpenTitan's controller.
expect_proven AdcChnselOneHot_A
expect_proven NoChannelWhileDisabled_A

foreach p {a_cycle_count a_valid_idle a_not_above a_within_1_lsb} { expect_proven $p }
expect_covered c_full_scale 24
expect_covered c_channel1 24
expect_fail a_within_half_lsb 24

regression_done
