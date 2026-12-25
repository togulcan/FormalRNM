# SPDX-License-Identifier: MIT
# Regression: traces with irrational numbers show values for all signals, also those outside the
# cone of influence, and VCD files contain the nearest number.

source [file join [file dirname [info script]] .. common.tcl]

set design {
    module m (input logic clk, input real x, input logic [3:0] n);
      real y, square, held = 0.5; int trunc; logic [3:0] n1;
      always_comb begin y = 3.0 * x + 1.0; square = x * x; trunc = $rtoi(100.0 * x); n1 = n + 1; end
      always_ff @(posedge clk) held <= x;
      always_comb assume (x > 0.0);
      default clocking @(posedge clk); endclocking
      a_root: assert property (x * x != 2.0);
      a_held: assert property (held * held != 3.0);
      a_cube: assert property (x * x * x != 2.0);
      a_two:  assert property (x * x != 4.0);
      c_root: cover property (x * x == 5.0);
      p_none: assert property (x * x >= 0.0);
    endmodule
}
expect_verdicts irrational $design {
    a_root FAIL a_held FAIL a_cube FAIL a_two FAIL c_root COVERED p_none HOLD
}

# Returns the values of each `real` or bit-vector signal at the end of a VCD file.
proc final_values {path} {
    set fh [open $path r]
    set text [read $fh]
    close $fh
    if {[string first "root-obj" $text] >= 0} { error "$path contains a polynomial" }
    if {[string first "reconstruction failed" $text] >= 0} { error "$path is not complete" }
    foreach line [split $text \n] {
        if {[regexp {^\$var \S+ \d+ (\S+) (\S+)} $line -> id name]} {
            set names($id) $name
        } elseif {[regexp {^([rb])(\S+) (\S+)$} $line -> kind value id]} {
            set values($names($id)) $value
        }
    }
    return [array get values]
}

proc expect_near {what value expected} {
    # Not `max`, which Tcl defines in init.tcl; the embedded interpreter may not find that file.
    set scale [expr {abs($expected) > 1.0 ? abs($expected) : 1.0}]
    if {abs($value - $expected) > 1e-12 * $scale} {
        error "REGRESSION FAILED: $what is $value, expected $expected"
    }
    puts "  OK: $what = $value"
}

set dir [expr {[info exists ::env(TMPDIR)] ? $::env(TMPDIR) : "/tmp"}]
set vcd [file join $dir "formalrnm_[pid]_irrational.vcd"]
foreach {prop signal root} [list a_root x [expr {sqrt(2.0)}] a_held held [expr {sqrt(3.0)}] \
                                 a_cube x [expr {2.0 ** (1.0 / 3.0)}] a_two x 2.0 \
                                 c_root x [expr {sqrt(5.0)}]] {
    foreach how {{-engine bmc} {-engine bmc -no_coi} {-engine kinduction}} {
        prove {*}$how -depth 3 -property $prop -vcd $vcd
        array unset v
        array set v [final_values $vcd]
        file delete -- $vcd
        expect_near "$prop $signal ($how)" $v($signal) $root
        expect_near "$prop y" $v(y) [expr {3.0 * $v(x) + 1.0}]
        expect_near "$prop square" $v(square) [expr {$v(x) * $v(x)}]
        scan $v(trunc) %b trunc
        expect_near "$prop trunc" $trunc [expr {int(100.0 * $v(x))}]
        scan $v(n) %b n
        scan $v(n1) %b n1
        expect_near "$prop n1" $n1 [expr {($n + 1) % 16}]
    }
}

regression_done
