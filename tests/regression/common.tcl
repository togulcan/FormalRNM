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

# Clock mode of the designs given as text.
set ::multiclock 0

# Reads, elaborates and converts a design given as text.
proc load_inline {tag sv_code args} {
    set dir [expr {[info exists ::env(TMPDIR)] ? $::env(TMPDIR) : "/tmp"}]
    set path [file join $dir "formalrnm_[pid]_${tag}.sv"]
    set fh [open $path w]
    puts $fh $sv_code
    close $fh
    set failed [catch {
        reset
        read_sv $path
        set_multiclock $::multiclock
        elaborate {*}$args
        convert
    } err opts]
    file delete -- $path
    if {$failed} {
        return -options $opts "\[$tag\]: $err"
    }
}

# Checks properties of an inline design against their known verdicts: HOLD, FAIL, COVERED or
# UNREACHABLE. Each is checked by BMC with and without cone-of-influence reduction, by
# k-induction, and together with all other properties, since each way selects properties itself.
proc expect_verdicts {tag sv_code verdicts {depth 6}} {
    load_inline $tag $sv_code
    foreach {prop expected} $verdicts {
        foreach how {{-engine bmc} {-engine bmc -no_coi} {-engine kinduction}} {
            set res [prove {*}$how -depth $depth -property $prop]
            set ok [expr {$expected eq "HOLD" ? $res in {PASS PROVEN} : $res eq $expected}]
            if {!$ok} {
                error "REGRESSION FAILED \[$tag\]: expected $prop to be $expected with '$how', got '$res'"
            }
        }
        puts "  OK ($expected) \[$tag\]: $prop"
    }
}

# Checks that an inline design is rejected with a message containing `expected`, and that the
# message names the source line.
proc expect_rejected {tag sv_code expected} {
    if {![catch {load_inline $tag $sv_code} err]} {
        error "REGRESSION FAILED \[$tag\]: expected an error, but the design was accepted"
    }
    if {[string first $expected $err] < 0} {
        error "\[$tag\]: expected an error containing '$expected', got: $err"
    }
    if {![regexp {_[^ ]*\.sv:[0-9]+} $err]} {
        error "\[$tag\]: the error does not name a source line: $err"
    }
    puts "  OK (rejected \[$tag\])"
}

# Call at the end of a regression script after all expectations pass so the
# final CLI exit code is 0 even when the last check was expect_fail.
proc regression_done {} {
    reset
}
