# SPDX-License-Identifier: MIT
# ADC controller of the OpenTitan Earl Grey chip, connected to the ADC of the same chip.

source [file join [file dirname [info script]] .. regression common.tcl]
set dir [file dirname [file normalize [info script]]]
set adc [file join $dir .. opentitan_adc]

read_sv -incdir $adc/rtl -define ANALOGSIM $adc/ast_pkg.sv
foreach f {adc_ctrl_reg_pkg adc_ctrl_pkg prim_flop prim_flop_2sync prim_cdc_rand_delay
           prim_sync_reqack prim_pulse_sync prim_intr_hw adc_ctrl_fsm adc_ctrl_intr adc_ctrl_core} {
    read_sv $dir/rtl/$f.sv
}
read_sv $adc/rtl/adc.sv $adc/rtl/adc_ana.sv $dir/adc_system.sv $dir/checks.sv

proc build {args} {
    clear_params
    clear_property
    expect_elab_ok adc_system -top adc_system {*}$args
}

# Step 1: the lemmas about the counters and the converted voltages.
build
foreach p {l_powerup_count l_sample_count l_value0 l_value1} { expect_proven $p 4 }

# Step 2: with the lemmas as assumptions, every assertion of OpenTitan and of checks.sv. The
# search for vacuous assertions is off because a filter needs 56 cycles to fire; the last check
# below shows that it does.
build -param USE_LEMMAS=1'b1
set_vacuity 0
if {[set res [prove -engine kinduction -depth 12]] ne "PROVEN"} {
    error "adc_system: expected all assertions to be PROVEN, got $res"
}

# The ADC needs a power-up time of at least 6: with 5, the controller breaks OpenTitan's rule.
build -param MIN_POWERUP=5
expect_fail ChannelStableOnAdcEn_A 9

# Must fail: the window is only as exact as the ADC. The trace is a complete wake-up.
build -param DIRECTED=1'b1
expect_fail a_too_strict 57

regression_done
