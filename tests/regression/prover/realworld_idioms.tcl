# SPDX-License-Identifier: MIT
# Small designs with the structure of published RNM designs that once made the tool fail.

source [file join [file dirname [info script]] .. common.tcl]

# A cover that needs a value through $rtoi in a feedback loop. The search must not diverge.
read [file join $::designs_dir multiclock digitised_feedback_loop.sv]
set_multiclock 1
expect_elab_ok loop_m -top loop_m
expect_covered c_ramp 14
expect_hold a_sw 8
set_multiclock 0

# The Horn clauses for Spacer must bind every shared wire before its use.
reset
read [file join $::designs_dir flash_adc_string_dac.sv]
expect_elab_ok adc_dac -top adc_dac
set res [prove -engine spacer -depth 2 -property a_err]
if {$res ne "PROVEN"} { error "REGRESSION FAILED: a_err: expected PROVEN, got $res" }

reset
read [file join $::designs_dir sar_adc_loop.sv]
expect_elab_ok sar_loop
foreach p {a_lo a_hi} {
    set res [prove -engine spacer -depth 6 -property $p]
    if {$res ne "PROVEN"} { error "REGRESSION FAILED: $p: expected PROVEN, got $res" }
}

regression_done
