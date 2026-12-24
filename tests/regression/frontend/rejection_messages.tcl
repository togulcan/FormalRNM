# SPDX-License-Identifier: MIT
# Every construct outside the supported subset must be rejected with a message that names the
# problem. Accepting one silently would mean proving something other than what was written.
#
# Complements soundness_rejection_matrix.tcl (complete modules); here each case is one line inside
# a common module, so it is cheap to add more.

source [file join [file dirname [info script]] .. common.tcl]

set tmp_dir [file join [file dirname [info script]] .. .. "_tmp_rejections_[pid]"]
file mkdir $tmp_dir
set failures {}
set checked 0

# mode: 0 = single-clock, 1 = multi-clock. `cases` is a flat list of {body message}.
proc expect_rejected {mode cases} {
    global tmp_dir failures checked
    foreach {body message} $cases {
        incr checked
        set path [file join $tmp_dir "case_$checked.sv"]
        set fh [open $path w]
        puts $fh "module m (input logic clk, a, b, c, input logic \[3:0\] v, input real x,
                          output logic q);
          $body
        endmodule"
        close $fh
        reset
        set_multiclock $mode
        if {[catch {read_sv $path; elaborate} err]} {
            # Rejected by the SystemVerilog front end: the case does not test this tool.
            lappend failures "NOT ELABORATED: $body\n      $err"
        } elseif {![catch {convert} err]} {
            lappend failures "ACCEPTED: $body"
        } elseif {[string first $message $err] < 0} {
            lappend failures "OTHER MESSAGE: $body\n      wanted: $message\n      got: $err"
        }
    }
}

# --- Assertions ---------------------------------------------------------------
foreach {property message} {
    {a[->1] |-> b}                      "repetitions"
    {a[*] |-> b}                        "unbounded"
    {a[*0:1] ##1 b |-> c}               "may be empty"
    {a |-> b[*1:2]}                     "ranged repetition"
    {a |-> ##[1:2] b ##1 c}             "before the last"
    {a ##[1:$] b |-> c}                 "unbounded"
    {a |-> ##[0:$] b}                   "unbounded"
    {a |-> strong(##[1:$] b)}           "unbounded"
    {a |-> ##65 b}                      "bound (64)"
    {a ##65 b |-> c}                    "bound (64)"
    {a |-> ##[1:65] b}                  "bound (64)"
    {(a ##1 b) implies c}               "'implies' with a sequence"
    {a implies (b implies (a ##1 c))}   "unsupported SVA assertion expression"
    {a |-> s_eventually b}              "unary SVA operator"
    {a |-> nexttime b}                  "unary SVA operator"
    {always a}                          "unary SVA operator"
    {a until b}                         "binary SVA operator"
    {a |-> b until_with c}              "binary SVA operator"
    {(a throughout (b ##1 c)) |-> a}    "unsupported SVA"
    {((a ##1 b) intersect (b ##1 c)) |-> a} "unsupported SVA"
    {((a ##1 b) within (b ##2 c)) |-> a} "unsupported SVA"
    {first_match(a ##[1:2] b) |-> c}    "unsupported SVA"
    {a |-> ((b ##1 c) and a)}           "unsupported SVA"
    {not (a ##1 b)}                     "unsupported SVA"
    {(a ##1 b) or c}                    "unsupported SVA"
    {a #-# b}                           "binary SVA operator"
    {if (a) b else c}                   "unsupported SVA"
    {accept_on (a) b}                   "unsupported SVA"
    {$past(a, 65)}                      "bound (64)"
    {$past(a, 1, b, @(posedge c))}      "multiple clock domains"
    {$rose(a, @(posedge c))}            "multiple clock domains"
    {$isunknown(v)}                     "$isunknown"
    {a |=> @(posedge b) c}              "clock"
    {a |=> @(negedge clk) c}            "clock"
} {
    expect_rejected 0 [list "assert property (@(posedge clk) $property);" $message]
}

# --- Clocks and drivers in single-clock mode ------------------------------------
expect_rejected 0 {
    {always_ff @(posedge clk iff a) q <= b;}                     "'iff' clause"
    {always_ff @(edge clk) q <= b;}                              "dual-edge"
    {always_ff @(posedge (clk & a)) q <= b;}                     "complex expression"
    {always_ff @(posedge v) q <= b;}                             "1-bit"
    {always_ff @(posedge clk) q <= b; always_ff @(negedge clk) assert (q);} "mixed clock edges"
    {always_ff @(posedge clk or negedge clk) q <= b;}            "conflicting edges"
    {always_ff @(posedge clk or posedge a) q <= b;}              "asynchronous reset branch"
    {always_ff @(posedge clk or posedge a or posedge c) if (a) q <= 0; else if (c) q <= 1; else q <= b;}
                                                                 "one async reset"
    {wire g = clk & a; always_ff @(posedge g) q <= b;}           "derived or internally driven clock"
    {logic g; always_ff @(posedge g) q <= b;}                    "undriven internal signal"
    {always @(posedge clk) q <= a; always @(posedge clk) q <= b;} "multiple sequential drivers"
    {always @(posedge clk) q <= a; assign q = b;}                "sequential and combinational"
    {assign q = b; always @(posedge clk) q <= a;}                "sequential and combinational"
    {assign q = a; assign q = b;}                                "multiple drivers"
    {logic [3:0] w; assign w[2:0] = 0; assign w[3:2] = 0;}       "overlapping"
    {initial q = 0; initial q = 1; always @(posedge clk) q <= a;} "multiple initial blocks"
    {initial q <= 0; always @(posedge clk) q <= a;}              "non-blocking"
    {always_comb q <= a;}                                        "non-blocking"
    {always_comb if (a) q = b;}                                  "latch inferred"
    {always_comb case (v) 0: q = a; 1: q = b; endcase}           "latch inferred"
}

# --- Statements and expressions ---------------------------------------------------
expect_rejected 0 {
    {function automatic logic f(output logic o); o = a; return b; endfunction logic o; always_comb q = f(o);}
                                                                 "unsupported expression kind"
    {always @(posedge clk) q = @(posedge a) b;}                  "intra-assignment event control"
    {always @(posedge clk) begin @(posedge a); q <= b; end}      "timing/delay control"
    {always @(posedge clk) begin #1; q <= b; end}                "timing/delay control"
    {always @(posedge clk) begin wait (a); q <= b; end}          "unsupported statement"
    {always @(posedge clk) fork q <= b; join}                    "fork blocks"
    {always @(posedge clk) fork q <= b; join_any}                "fork blocks"
    {always @(posedge clk) begin q = 0; fork q = 1; join_none end} "fork blocks"
    {always_comb begin q = 0; for (int i = 0; i < v; i++) q = !q; end} "compile-time constant"
    {always_comb begin q = 0; repeat (v) q = !q; end}            "compile-time constant"
    {always_comb begin q = 0; while (a) q = b; end}              "unsupported statement"
    {always_comb begin q = 0; forever q = b; end}                "unsupported statement"
    {function automatic logic f(int n); return f(n + 1); endfunction assign q = f(0);} "inline depth"
    {assign q = $sin(x) > 0.5;}                                  "$sin"
    {assign q = $sqrt(x) > 0.5;}                                 "$sqrt"
    {assign q = (x ** 0.5) > 0.5;}                               "constant integer exponent"
    {assign q = (v ** v) > 1;}                                   "constant integer exponent"
    {assign q = $random > 0;}                                    "$random"
    {assign q = v === 4'b1x0z;}                                  "x"
    {string s = "x"; assign q = s == "y";}                       "unknown symbol: s"
    {logic d [int]; always_comb q = d[0];}                       "unknown symbol: d"
    {logic d [$]; always_comb q = d[0];}                         "unknown symbol: d"
    {event e; always @(posedge clk) -> e;}                       "unsupported statement"
    {always @(posedge clk) force q = a;}                         "unsupported statement"
    {class k; int i; endclass k o; assign q = o == null;}        "unknown symbol: o"
    {chandle h; assign q = h == null;}                           "unknown symbol: h"
}

# --- Multi-clock mode ---------------------------------------------------------------
expect_rejected 1 {
    {always @(posedge clk iff a) q <= b;}                        "'iff' clause"
    {always @(posedge (clk & a)) q <= b;}                        "complex expression"
    {always @(posedge v) q <= b;}                                "requires a 1-bit"
    {always @(edge v) q <= b;}                                   "requires a 1-bit"
    {assert property (@(posedge a) b |=> @(posedge clk) c);}     "more than one clock"
    {assert property (@(posedge a) $past(b, 1, 1'b1, @(posedge c)));} "more than one clock"
    {initial q = 0; wire n = ~q; always @(posedge n) q <= ~q;}   "self-timed"
    {always @(posedge clk) q <= a; always @(posedge b) q <= c;}  "multiple sequential drivers"
    {always @(posedge clk) q <= a; assign q = b;}                "sequential and combinational"
    {initial q = 0; logic d; initial d = 0; always @(posedge clk) d <= ~d;
     always @(posedge clk or posedge d) q <= $past(a);}          "more than once"
}

file delete -force $tmp_dir
if {[llength $failures] > 0} {
    puts [join $failures "\n"]
    error "[llength $failures] of $checked cases were not rejected as expected"
}
puts "All $checked unsupported constructs are rejected with a specific message."
