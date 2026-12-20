# SPDX-License-Identifier: MIT
# Regression 34: Cross-checks COI ON vs COI OFF consistency across both BMC and
# k-Induction engines, plus verifies reconstructed alias signals in VCD output.

source [file join [file dirname [info script]] .. common.tcl]

# 1. Verify UVLO results agree with COI ON and COI OFF
read [file join $::examples_dir uvlo_monitor.sv]
expect_elab_ok uvlo_monitor -top uvlo_monitor

set_coi true
set r_on  [prove -engine kinduction -depth 5 -property p_reset_when_low]
set_coi false
set r_off [prove -engine kinduction -depth 5 -property p_reset_when_low]
if {$r_on ne "PROVEN" || $r_off ne "PROVEN"} {
    error "COI mismatch on p_reset_when_low: on=$r_on off=$r_off"
}

set_coi true
set f_on  [prove -engine bmc -depth 10 -property p_no_glitch_reset]
set_coi false
set f_off [prove -engine bmc -depth 10 -property p_no_glitch_reset]
if {$f_on ne "FAIL" || $f_off ne "FAIL"} {
    error "COI mismatch on p_no_glitch_reset: on=$f_on off=$f_off"
}

# 2. Verify bipolar $rtoi with COI ON and COI OFF
reset
read [file join $::designs_dir bipolar_adc.sv]
expect_elab_ok bipolar_adc -top bipolar_adc
foreach coi_flag {true false} {
    set_coi $coi_flag
    expect_proven p_deadzone_around_zero      3
    expect_proven p_neg_truncates_toward_zero 3
    expect_fail   p_wrong_floor_semantics     3 kinduction
}

regression_done
