# SPDX-License-Identifier: MIT
# Older but common coding styles that real designs use.

source [file join [file dirname [info script]] .. common.tcl]

expect_verdicts "sensitivity list" {
    module m (input logic clk, input real a, b, input logic s, output real y);
      always @(a or b, s) if (s) y = a; else y = b;
      p_ok:  assert property (@(posedge clk) y == (s ? a : b));
      p_bad: assert property (@(posedge clk) y == a);
    endmodule
} {p_ok HOLD p_bad FAIL}

# One module-level loop variable for all blocks, as in Verilog-2001.
expect_verdicts "shared loop variable" {
    module m (input logic clk, rst_n, input logic [3:0] d, output logic [3:0] q [0:1][0:2]);
      integer i, j;
      genvar g;
      generate for (g = 0; g < 2; g = g + 1) begin : lane
        always @(posedge clk or negedge rst_n)
          if (!rst_n) for (i = 0; i < 3; i = i + 1) q[g][i] <= 0;
          else begin
            q[g][0] <= d + g;
            for (i = 1; i < 3; i = i + 1) q[g][i] <= q[g][i-1];
          end
      end endgenerate
      logic [4:0] ones;
      always @* begin
        ones = 0;
        for (i = 0; i < 2; i = i + 1) for (j = 0; j < 4; j = j + 1) ones = ones + q[i][0][j];
      end
      default clocking @(posedge clk); endclocking
      default disable iff (!rst_n);
      p_pipe: assert property (##2 q[1][2] == $past(q[1][0], 2));
      p_lane: assert property (d == 3 |=> q[0][0] == 3 && q[1][0] == 4);
      p_ones: assert property (ones <= 8);
      p_bad:  assert property (ones <= 6);
    endmodule
} {p_pipe HOLD p_lane HOLD p_ones HOLD p_bad FAIL}

# A loop variable that is also used after the loop is an ordinary variable.
expect_verdicts "loop variable read later" {
    module m (input logic clk, input logic [3:0] v, output logic [2:0] n);
      integer i;
      always @* begin
        for (i = 0; i < 4; i = i + 1) ;
        n = i;
      end
      p_n:   assert property (@(posedge clk) n == 4 && i == 4);
      p_bad: assert property (@(posedge clk) i == 3);
    endmodule
} {p_n HOLD p_bad FAIL}

# The items cover all values, so nothing is latched.
expect_verdicts "full case" {
    module m (input logic clk, input logic [1:0] s, input real a, output real y);
      always_comb case (s) 0: y = a; 1: y = a + 1.0; 2: y = a + 2.0; 3: y = a + 3.0; endcase
      p_ok:  assert property (@(posedge clk) y == a + s);
      p_bad: assert property (@(posedge clk) y < a + 3.0);
    endmodule
} {p_ok HOLD p_bad FAIL}

expect_verdicts "powers of two" {
    module m (input logic clk, input logic [3:0] d, output real y);
      always_comb begin y = 0.0; for (int k = 0; k < 4; k++) y = y + d[k] * 2.0 ** (k - 4); end
      p_ok:  assert property (@(posedge clk) y == d / 16.0);
      p_bad: assert property (@(posedge clk) y < 0.9);
    endmodule
} {p_ok HOLD p_bad FAIL}

expect_verdicts "random stimulus" {
    module m (input logic clk, output real noise);
      logic [6:0] n;
      always_ff @(posedge clk) n <= $urandom % 100;
      assign noise = n / 100.0;
      p_ok:  assert property (@(posedge clk) ##1 noise < 1.0);
      p_bad: assert property (@(posedge clk) ##1 noise < 0.99);
    endmodule
} {p_ok HOLD p_bad FAIL}

expect_verdicts "bound checker" {
    module gain (input logic clk, input real x, output real y);
      parameter real K = 2.0;
      always_ff @(posedge clk) y <= K * x;
    endmodule
    module chk (input logic clk, input real x, y);
      default clocking @(posedge clk); endclocking
      p_two:   assert property (##1 y == 2.0 * $past(x));
      p_delay: assert property (##1 y == $past(y) + 2.0 * $past(x) - $past(y));
    endmodule
    bind gain chk c (.*);
    module m (input logic clk, input real x, output real y, z);
      gain #(2.0) g (.clk, .x, .y);
      gain #(3.0) h (.clk, .x, .y(z));
    endmodule
} {g.c.p_two HOLD g.c.p_delay HOLD h.c.p_two FAIL}

# `default clocking` counts: a property on the other edge cannot share the single clock.
if {![catch {load_inline "clocking" {
    module m (input logic clk, a, output logic q);
      always_ff @(posedge clk) q <= a;
      default clocking @(negedge clk); endclocking
      p: assert property (q == q);
    endmodule
}} err]} {
    error "REGRESSION FAILED: `default clocking @(negedge clk)` was ignored"
}
puts "  OK (rejected): $err"

# An incomplete `case` still infers a latch.
if {![catch {load_inline "partial case" {
    module m (input logic [1:0] s, output logic y);
      always_comb case (s) 0: y = 0; 1: y = 1; 2: y = 0; endcase
    endmodule
}} err] || [string first "latch" $err] < 0} {
    error "REGRESSION FAILED: an incomplete case must infer a latch"
}

# Files with and without `timescale can be combined.
set dir [expr {[info exists ::env(TMPDIR)] ? $::env(TMPDIR) : "/tmp"}]
set files {}
foreach {name text} {
    a "`timescale 1ns/1ps\nmodule leaf (input logic a, output logic b); assign b = a; endmodule"
    b "module m (input logic a, output logic b); leaf u (.*); endmodule"
} {
    set path [file join $dir "formalrnm_[pid]_ts_$name.sv"]
    set fh [open $path w]; puts $fh $text; close $fh
    lappend files $path
}
reset
set failed [catch {foreach f $files {read_sv $f}; elaborate -top m; convert} err]
file delete -- {*}$files
if {$failed} { error "REGRESSION FAILED: mixed timescales: $err" }

# String literals are numbers made of characters. A shorter one gets zeros on the left.
expect_verdicts "string literals" {
    module m #(parameter KIND = "Status") (input logic clk, input logic [23:0] x);
      logic [31:0] name;
      assign name = "ab";
      default clocking @(posedge clk); endclocking
      a_value:   assert property (name == 32'h0000_6162);
      a_compare: assert property (x == "abc" |-> x[7:0] == "c" && x[23:16] == 8'h61);
      a_short:   assert property (x == "bc" |-> x[23:16] == 0);
      a_inside:  assert property (KIND inside {"Event", "Status"});
      a_not_in:  assert property (KIND inside {"Event", "Statu"});
      a_member:  assert property (x inside {"abc", "bc"} |-> x[15:0] == "bc");
      a_wrong:   assert property (x inside {"abc", "bc"} |-> x == "abc");
    endmodule
} {a_value HOLD a_compare HOLD a_short HOLD a_inside HOLD a_not_in FAIL a_member HOLD a_wrong FAIL}

# Assertions in an initial block run once, at time 0. An assumption there does not hold forever.
expect_verdicts "initial assertions" {
    `timescale 1ns/1ps
    module m (input logic clk, rst_n, d, output logic [3:0] q, output logic seen);
      always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) q <= 0; else q <= q + 1;
      always_ff @(posedge clk or negedge rst_n)
        if (!rst_n) seen <= 0; else seen <= seen | d;
      logic settled;
      assign settled = 1'b1;
      initial begin
        a_start: assert (q == 0);
        #1ps;
        a_after_delay: assert (settled);
        a_wrong: assert (q == 1);
      end
      initial m_start: assume (!d);
      initial a_assumed: assert (!d);
      a_not_ever: assert property (@(posedge clk) !seen);
    endmodule
} {a_start HOLD a_after_delay HOLD a_wrong FAIL a_assumed HOLD a_not_ever FAIL}
foreach {tag body message} {
    long_delay        {initial begin #5ns; assert (x); end}            "delay control"
    late_assignment   {initial begin #1ps; x = 1; end}                 "after a delay"
    initial_property  {initial assert property (@(posedge clk) x);}    "concurrent assertions"
} {
    expect_rejected $tag "`timescale 1ns/1ps\nmodule m (input logic clk); logic x;\n$body\nendmodule" \
        $message
}

# There are no unknown bits in the model, so `$isunknown` is 0 (with a warning).
expect_verdicts "isunknown" {
    module m (input logic clk, input logic [3:0] x);
      a_known:   assert property (@(posedge clk) !$isunknown(x));
      a_unknown: assert property (@(posedge clk) $isunknown(x));
    endmodule
} {a_known HOLD a_unknown FAIL}

regression_done
