# SPDX-License-Identifier: MIT
# Shows that OpenTitan's SrcPulseCheck_M misses pulses that come too early.
source [file join [file dirname [info script]] .. .. tests regression common.tcl]
set dir [file dirname [file normalize [info script]]]
set ctrl [file join $dir .. .. tests opentitan_adc_ctrl rtl]
add_include [file join $dir .. .. tests opentitan_adc rtl]
foreach f {prim_flop prim_flop_2sync prim_pulse_sync} { read_sv $ctrl/$f.sv }
read_sv $dir/pulse_sync_checks.sv $dir/formal.sv

expect_elab_ok pulse_sync_formal -top pulse_sync_formal
set_multiclock 1
# expected verdict, engine, depth, property
proc check {expected engine depth property args} {
    set result [prove -engine $engine -depth $depth -property $property {*}$args]
    if {$result ne $expected} { error "$property: expected $expected, got $result" }
}
check PROVEN  spacer 10 a_flag_only_in_dst_pulse
check PROVEN  spacer 10 a_second_pulse_never_flagged
check FAIL    bmc     8 a_early_pulse_is_flagged
check COVERED bmc    14 c_lost_silently

expect_elab_ok pulse_sync_level_formal -top pulse_sync_level_formal
set_multiclock 1
check PROVEN kinduction 6 a_one_in_flight
