# SPDX-License-Identifier: MIT
# Processes with delays. tests/cosim/delays.py compares random ones with a simulator; the designs
# here have inputs, or cover single rules and messages.

source [file join [file dirname [info script]] .. common.tcl]

# --- Default mode: a process may generate the clock ---------------------------------

foreach {tag generator} {
    toggle        {logic clk = 0; always #5 clk = ~clk;}
    nonblocking   {logic clk; initial clk = 0; always #5 clk <= !clk;}
    block         {logic clk; always begin clk = 0; #5; clk = 1; #5; end}
    constants     {logic clk; always begin #3 clk = 1'b1; #2.5 clk = 1'b0; end}
    forever_loop  {logic clk; initial begin clk = 0; #20; forever #5 clk = ~clk; end}
} {
    expect_verdicts "clock $tag" "
        module dut (input logic clk, d, output logic q);
          always_ff @(posedge clk) q <= d;
          a_q:   assert property (@(posedge clk) 1 |=> q == \$past(d));
          a_low: assert property (@(posedge clk) !q);
        endmodule
        module tb (input logic d);
          $generator
          logic q;
          dut u (.*);
        endmodule" {u.a_q HOLD u.a_low FAIL}
}

foreach {tag body message} {
    other_process  {always #5 q = a;}                                       "--multiclock"
    reset          {logic r; initial begin r = 0; #20 r = 1; end}           "--multiclock"
    never_toggles  {logic c; always #5 c = 1;}                              "--multiclock"
    pulse          {logic c; always #5 begin c = 1; c = 0; end}             "--multiclock"
    not_the_clock  {logic c = 0; always #5 c = ~c;
                    always @(posedge clk) q <= a;}                          "not the clock"
    unused         {logic c = 0; always #5 c = ~c;}                         "not the clock"
    two_drivers    {logic c = 0; always #5 c = ~c; assign c = a;}           "driven by both"
    two_clocks     {logic c = 0; always #5 c = ~c; logic p;
                    always @(posedge clk) q <= a; always @(posedge c) p <= a;} "multiple clock"
} {
    expect_rejected $tag "module m (input logic clk, a, output logic q);\n$body\nendmodule" $message
}

# --- Multi-clock mode ----------------------------------------------------------------

set ::multiclock 1

# The reset is released between two clock edges. Inputs change at any time in between.
expect_verdicts "testbench" {
    module tb (input logic d);
      logic clk = 0, rst_n, q;
      logic [2:0] n;
      always #5 clk = ~clk;
      initial begin rst_n = 0; #12 rst_n = 1; end
      always_ff @(posedge clk or negedge rst_n) if (!rst_n) n <= 0; else n <= n + 1;
      always_ff @(posedge clk) q <= d;
      a_reset:   assert property (@(posedge clk) !rst_n |-> n == 0);
      a_q:       assert property (@(posedge clk) 1 |=> q == $past(d));
      a_stable:  assert property (@(posedge clk) $stable(d));
      c_count:   cover  property (@(posedge clk) n == 3);
      c_glitch:  cover  property (@(posedge d) clk && rst_n);
      a_no_edge: assert property (@(posedge rst_n) !clk);
      a_wrong:   assert property (@(posedge rst_n) clk);
    endmodule
} {a_reset HOLD a_q HOLD a_stable FAIL c_count COVERED c_glitch COVERED a_no_edge HOLD
   a_wrong FAIL} 14

# An input clock and a process with delays have no common time base: any number of clock edges can
# occur between two wake-ups, but none at the same moment.
expect_verdicts "asynchronous input clock" {
    module tb (input logic clk);
      logic osc = 0, seen = 0;
      int edges = 0;
      always #1 osc = ~osc;
      always @(posedge clk) edges <= edges + 1;
      always @(posedge osc) seen <= clk;
      a_none:  assert property (@(posedge osc) edges == 0);
      c_many:  cover  property (@(posedge osc) edges == 3);
      c_alone: cover  property (@(posedge clk) $past(edges, 2) == 0 && !osc);
    endmodule
} {a_none FAIL c_many COVERED c_alone COVERED} 10

# Of two delays, the shorter one ends first; equal ones end together.
expect_verdicts "order of wake-ups" {
    `timescale 1ns/1ps
    module tb;
      logic a = 0, b = 0, c = 0;
      always #2 a = ~a;
      always #3 b = ~b;
      always #1.5 c = ~c;
      a_first:  assert property (@(posedge b) a |=> !a);   // 3 ns, 9 ns, ...
      a_same:   assert property (@(posedge b) c);           // sampled before c falls
      a_wrong:  assert property (@(negedge a) b == c);      // 4 ns: 1 and 0
    endmodule
} {a_first HOLD a_same HOLD a_wrong FAIL} 20

# Delays count in the time unit of their module and are rounded to its precision.
expect_verdicts "time scales" {
    `timescale 10ns/1ns
    module slow (output logic x); initial begin x = 0; #1.26 x = 1; end endmodule // 13 ns
    `timescale 1ns/1ps
    module tb;
      logic x, early = 0, late = 0;
      parameter real EARLY = 12.999;
      slow u (.*);
      initial #EARLY early = 1;
      initial #13.001 late = 1;
      a_order: assert property (@(posedge x) early && !late);
      a_wrong: assert property (@(posedge x) !early);
    endmodule
} {a_order HOLD a_wrong FAIL}

# `<=` takes effect after everything that `=` has triggered, for all types.
expect_verdicts "assignment kinds" {
    module tb;
      logic clk = 0, clk2 = 0, d = 0, e = 0, qd = 0, qe = 0, qc = 0;
      real r = 0.0, qr = 0.0;
      always #5 clk = ~clk;
      always #5 clk2 <= ~clk2;
      initial #5 begin d <= 1; e = 1; r <= 2.5; end
      always @(posedge clk) begin qd <= d; qe <= e; qr <= r; end
      always @(posedge clk2) qc <= d;
      initial #7 begin
        a_old:   assert (!qd && qr == 0.0);
        a_new:   assert (qe && qc);
        a_done:  assert (d && r == 2.5);
        a_wrong: assert (qd);
      end
    endmodule
} {a_old HOLD a_new HOLD a_done HOLD a_wrong FAIL}

# Code at time 0 gives initial values. It reads what was there before.
expect_verdicts "start" {
    module tb;
      int i = 1, x, y, k;
      logic n = 0, m;
      initial begin x = i; i = i + 2; y = i; a_read: assert (i == 3); end
      initial begin n <= 1; #1 a_n: assert (n); end
      initial begin m = n; a_before: assert (!n); #1 a_m: assert (!m); a_bad: assert (m); end
      always begin int c; k = c; c++; #2; end
      initial #1 a_x: assert (x == 1 && y == 3 && i == 3 && k == 0);
      initial #3 a_k: assert (k == 1);
    endmodule
} {a_read HOLD a_n HOLD a_before HOLD a_m HOLD a_bad FAIL a_x HOLD a_k HOLD}

expect_verdicts "loops" {
    module tb;
      localparam N = 3;
      int n = 0, m = 0, steps = 0;
      initial begin
        repeat (N) #2 n = n + 1;
        repeat (0) #2 n = 100;
        n = n * 10;
        forever begin : beat
          automatic int twice = 2 * steps;
          #5;
          steps = steps + 1;
          m = twice;
        end
      end
      initial begin
        #5.9 a_two:   assert (n == 2);
        #1   a_three: assert (n == 30 && m == 0 && steps == 0);
        #15  a_steps: assert (steps == 3 && m == 4);
             a_wrong: assert (steps == 4);
      end
    endmodule
} {a_two HOLD a_three HOLD a_steps HOLD a_wrong FAIL} 14

# Nothing changes after `$finish`, not even an input.
expect_verdicts "finish" {
    module tb (input logic clk, d);
      logic osc = 0;
      int n = 0;
      always #10 osc = ~osc;
      always @(posedge osc) n <= n + 1;
      initial #35 $finish;
      c_two:   cover property (@(posedge clk) n == 2);
      a_max:   assert property (@(posedge clk) n <= 2);
      a_d:     assert property (@(posedge d) n < 2);
    endmodule
} {c_two COVERED a_max HOLD a_d FAIL} 12
expect_verdicts "nothing after finish" {
    module tb (input logic clk);
      logic over = 0;
      initial begin #5; over = 1; $finish; over = 0; end
      a_never: assert property (@(posedge clk) !over);
    endmodule
} {a_never HOLD} 8

# Too many wake-ups for a common counter: each process counts down by itself.
load_inline "unrelated delays" {
    `timescale 1ns/1ps
    module tb;
      logic a = 0, b = 0;
      int na = 0, nb = 0;
      always #3.1 a = ~a;
      always #5.2 b = ~b;
      always @(posedge a) na <= na + 1;
      always @(posedge b) nb <= nb + 1;
      a_ratio: assert property (@(posedge b) na >= nb && na <= 2 * nb + 1);
      a_wrong: assert property (@(posedge b) na <= nb + 1);
      initial begin #100us; $finish; end
    endmodule
}
expect_hold a_ratio 14
expect_fail a_wrong 14
expect_verdicts "unrelated delays and inputs" {
    `timescale 1ns/1ps
    module tb (input logic d);
      logic a = 0, b = 0, q = 0;
      always #3.333 a = ~a;
      always #5.001 b = ~b;
      always @(posedge a) q <= d;
      initial #8 $finish;
      c_q:    cover property (@(posedge b) q);
      a_both: assert property (@(negedge a) b);   // 6.666 ns
      c_late: cover property (@(posedge d) b && !a);
      c_past: cover property (@(posedge a) b);    // 9.999 ns
    endmodule
} {c_q COVERED a_both HOLD c_late COVERED c_past UNREACHABLE} 6

# A single wake-up needs no counter, so such clocks are as easy to prove as input clocks.
load_inline "proof" {
    module tb (input logic d);
      logic clk = 0, clk2;
      logic [3:0] n = 0;
      always #5 clk = ~clk;
      always begin clk2 = 0; #7; clk2 = 1; #7; end
      always @(posedge clk) n <= n == 9 ? 0 : n + 1;
      a_n:    assert property (@(posedge clk) n <= 9);
      a_both: assert property (@(posedge clk2) n <= 9);
    endmodule
}
expect_proven a_n
expect_proven a_both

foreach {tag body message} {
    zero          {always #0 q = a;}                                       "delay of zero"
    rounded       {always #0.2 q = a;}                                     "delay of zero"
    negative      {initial #(-3) q = a;}                                   "negative delay"
    variable      {int n = 3; always #n q = a;}                            "not a constant"
    conditional   {initial begin q = 0; if (a) #5 q = 1; end}              "conditional statement"
    for_loop      {initial for (int i = 0; i < 3; i++) #5 q = a;}          "conditional statement"
    event         {initial begin #5; @(posedge clk); q = 1; end}           "event control"
    in_task       {task t; #5 q = a; endtask always begin t(); #1; end}    "timing/delay control"
    in_block      {always @(posedge clk) begin #1; q = a; end}             "timing/delay control"
    no_delay      {initial begin #5; forever q = a; end}                   "never ends"
    both_kinds    {initial begin #5 q = a; #5 q <= a; end}                 "both `=` and `<=`"
    intra         {always begin #5; q = #1 a; end}                         "blocking assignment"
    property      {always begin #5; assert property (@(posedge clk) a); end} "concurrent"
    two_drivers   {always #5 q = a; always #7 q = a;}                      "multiple sequential"
    finish_first  {initial begin $finish; #5; end}                         "time 0"
    long          {initial #2s; initial #7000s q = 1;}                     "too long"
} {
    expect_rejected $tag "module m (input logic clk, a, output logic q);\n$body\nendmodule" $message
}

regression_done
