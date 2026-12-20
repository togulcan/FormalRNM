# SPDX-License-Identifier: MIT
# Regression 01: UVLO monitor (hysteretic comparator + +20 mV offset + 2-cycle deglitcher).

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::examples_dir uvlo_monitor.sv]
expect_elab_ok uvlo_monitor -top uvlo_monitor

expect_hold p_reset_when_low   10
expect_hold p_hysteresis_holds 10
expect_fail p_no_glitch_reset  10

# Verify counterexample VCD export works for the failing property.
set vcd_path [file join /tmp formalrnm_reg01_uvlo.vcd]
file delete -force $vcd_path
if {![write_vcd $vcd_path -property p_no_glitch_reset]} {
    error "REGRESSION FAILED: expected write_vcd to write a CEX for p_no_glitch_reset"
}
if {![file exists $vcd_path] || [file size $vcd_path] == 0} {
    error "REGRESSION FAILED: VCD file '$vcd_path' was not created or is empty"
}
file delete -force $vcd_path

regression_done
