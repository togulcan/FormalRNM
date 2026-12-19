# SPDX-License-Identifier: MIT
# Shared helpers for FormalRNM Tcl regression scripts.

set ::reg_dir      [file normalize [file dirname [info script]]]
set ::repo_root    [file normalize [file join $::reg_dir .. ..]]
set ::examples_dir [file join $::repo_root examples]
set ::designs_dir  [file join $::reg_dir designs]

proc expect_hold {prop {depth 10}} {
    set res [prove -engine bmc -depth $depth -property $prop]
    if {$res ne "PASS"} {
        error "REGRESSION FAILED: expected '$prop' to HOLD (PASS) at depth $depth, got '$res'"
    }
    puts "  OK (HOLD): $prop (depth=$depth)"
}

proc expect_proven {prop {max_k 10}} {
    set res [prove -engine kinduction -depth $max_k -property $prop]
    if {$res ne "PROVEN"} {
        error "REGRESSION FAILED: expected '$prop' to be PROVEN (unbounded) within k<$max_k, got '$res'"
    }
    puts "  OK (PROVEN unbounded): $prop"
}

proc expect_fail {prop {depth 10} {engine bmc}} {
    set res [prove -engine $engine -depth $depth -property $prop]
    if {$res ne "FAIL"} {
        error "REGRESSION FAILED: expected '$prop' to FAIL (SAT) at depth $depth, got '$res'"
    }
    puts "  OK (FAIL): $prop (depth=$depth, engine=$engine)"
}

proc expect_covered {prop {depth 10} {engine bmc}} {
    set res [prove -engine $engine -depth $depth -property $prop]
    if {$res ne "COVERED"} {
        error "REGRESSION FAILED: expected cover '$prop' to be COVERED at depth $depth, got '$res'"
    }
    puts "  OK (COVERED): $prop (depth=$depth, engine=$engine)"
}

proc expect_unreachable {prop {depth 10} {engine bmc}} {
    set res [prove -engine $engine -depth $depth -property $prop]
    if {$res ne "UNREACHABLE"} {
        error "REGRESSION FAILED: expected cover '$prop' to be UNREACHABLE at depth $depth, got '$res'"
    }
    puts "  OK (UNREACHABLE): $prop (depth=$depth, engine=$engine)"
}

proc expect_elab_ok {expected_top args} {
    set top [elaborate {*}$args]
    if {$top ne $expected_top} {
        error "REGRESSION FAILED: expected top '$expected_top', got '$top'"
    }
    return $top
}

proc expect_elab_error {args} {
    if {![catch {elaborate {*}$args} res]} {
        error "REGRESSION FAILED: expected elaboration error, but succeeded with '$res'"
    }
}

# Call at the end of a regression script after all expectations pass so the
# final CLI exit code is 0 even when the last check was expect_fail.
proc regression_done {} {
    reset
}
