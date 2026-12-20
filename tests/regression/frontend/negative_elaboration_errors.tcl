# SPDX-License-Identifier: MIT
# Regression 18: Negative frontend / Tcl command error-handling tests.

source [file join [file dirname [info script]] .. common.tcl]

# 1. Elaborating with no staged files must error cleanly.
expect_elab_error

# 2. Nonexistent RTL file must fail elaboration.
read /nonexistent/path/missing_dut.sv
expect_elab_error
reset

# 3. Invalid parameter override syntax must raise a Tcl error.
if {![catch {elaborate -param BAD_NO_EQUALS} err]} {
    error "expected error on malformed -param"
}

# 4. Invalid depth (0 or non-numeric) must raise a Tcl error.
if {![catch {set_depth 0} err]} {
    error "expected error on set_depth 0"
}
if {![catch {set_depth abc} err]} {
    error "expected error on set_depth abc"
}

# 5. Syntax error in SV file must fail elaboration cleanly.
set bad_sv [file join /tmp formalrnm_reg18_bad.sv]
set fh [open $bad_sv w]
puts $fh "module broken(input logic a; assign a = ; endmodule"
close $fh

read $bad_sv
expect_elab_error
file delete -force $bad_sv

puts "  OK: all negative error-handling checks passed"
regression_done
