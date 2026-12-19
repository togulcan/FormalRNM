# SPDX-License-Identifier: MIT
# Regression 00: Every SV-RNM design in examples/ and tests/regression/designs/
# must parse and elaborate cleanly under -DFORMAL.

source [file join [file dirname [info script]] common.tcl]

set all_sv [concat \
    [lsort [glob [file join $::examples_dir *.sv]]] \
    [lsort [glob [file join $::designs_dir *.sv]]]]

if {[llength $all_sv] < 16} {
    error "expected at least 16 SV-RNM regression designs, found [llength $all_sv]"
}

foreach sv $all_sv {
    reset
    read $sv
    set top [elaborate]
    puts "  OK (ELAB): [file tail $sv] -> top=$top"
}

regression_done
