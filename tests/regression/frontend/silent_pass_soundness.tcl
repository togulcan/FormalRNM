# SPDX-License-Identifier: MIT
# Constructs that once made a false property pass, or that were dropped without a message.
# Every design contains properties that must fail as well as ones that must hold.

source [file join [file dirname [info script]] .. common.tcl]

# Assertions with the same label in several instances are separate properties.
expect_verdicts same_label_instances {
    module lim #(parameter real MAX = 1.0) (input logic clk, input real v);
      c_lim: assert property (@(posedge clk) v <= MAX);
    endmodule
    module m (input logic clk, input real va, input real vb);
      a_va: assume property (@(posedge clk) va <= 0.5);
      lim u0 (.clk, .v(va));
      lim u1 (.clk, .v(vb));
    endmodule
} {u0.c_lim HOLD u1.c_lim FAIL}
if {[prove -depth 3] ne "FAIL"} { error "checking all properties must find u1.c_lim" }
if {[prove -depth 3 -jobs 4] ne "FAIL"} { error "parallel checking must find u1.c_lim" }
if {[prove -depth 3 -property c_lim] ne "FAIL"} { error "a bare label must select all matches" }
if {![catch {prove -property u2.c_lim} err]} { error "an unknown property must be an error" }

# The same in generate loops (whose index need not start at 0) and arrays of instances.
expect_verdicts same_label_generate {
    module m (input logic clk, input logic [3:0] a);
      a_low: assume property (@(posedge clk) !a[1] && !a[0]);
      for (genvar i = 1; i < 4; i++) begin : g
        chk: assert property (@(posedge clk) !a[i]);
      end
    endmodule
} {g[1].chk HOLD g[2].chk FAIL g[3].chk FAIL}

expect_verdicts instance_array {
    module bitchk (input logic clk, input logic a, output logic y);
      assign y = ~a;
      c_zero: assert property (@(posedge clk) !a);
    endmodule
    module m (input logic clk, input logic [2:0] a, output logic [2:0] y);
      a_low: assume property (@(posedge clk) !a[0]);
      bitchk u[2:0] (.clk(clk), .a(a), .y(y));
      p_inv: assert property (@(posedge clk) y == ~a);
      p_inv_false: assert property (@(posedge clk) y == a);
    endmodule
} {u[0].c_zero HOLD u[1].c_zero FAIL u[2].c_zero FAIL p_inv HOLD p_inv_false FAIL}

# Two properties with one label in the same scope of a loop body are still both checked.
expect_verdicts unlabelled {
    module m (input logic clk, input logic a);
      always_ff @(posedge clk) begin
        for (int i = 0; i < 2; i++) chk: assert (i == 0 || a);
      end
    endmodule
} {chk FAIL}

# Bits without a driver are unknown, not 0.
expect_verdicts undriven_bits {
    module m (input logic clk, input logic [3:0] a, output logic [7:0] y);
      typedef struct packed { logic [3:0] hi; logic [3:0] lo; } pair_t;
      pair_t s;
      assign y[3:0] = a;
      assign s.lo = a;
      p_driven: assert property (@(posedge clk) y[3:0] == a && s.lo == a);
      p_undriven: assert property (@(posedge clk) y[7:4] == 4'd0);
      p_field: assert property (@(posedge clk) s.hi == 4'd0);
    endmodule
} {p_driven HOLD p_undriven FAIL p_field FAIL}

# `default disable iff` applies to properties without their own.
expect_verdicts default_disable {
    module m (input logic clk, input logic rst, input logic a);
      default disable iff (rst);
      a_a: assume property (@(posedge clk) a);
      p_default: assert property (@(posedge clk) a);
      p_own: assert property (@(posedge clk) disable iff (1'b0) a);
    endmodule
} {p_default HOLD p_own FAIL}

# Assertions and assumptions inside a function apply only when the call is reached.
expect_verdicts function_path {
    module m (input logic clk, input logic en, input logic [3:0] d);
      function automatic logic [3:0] narrow(input logic [3:0] x);
        assume (x < 4'd4);
        return x;
      endfunction
      logic [3:0] q;
      always_comb begin
        q = 4'd0;
        if (en) q = narrow(d);
      end
      p_en: assert property (@(posedge clk) en |-> d < 4'd4);
      p_always: assert property (@(posedge clk) d < 4'd4);
    endmodule
} {p_en HOLD p_always FAIL}

expect_verdicts short_circuit_path {
    module m (input logic clk, input logic en, input logic [3:0] d);
      function automatic logic big(input logic [3:0] x);
        c_called: assert (x > 4'd2);
        return x > 4'd8;
      endfunction
      logic y;
      always_comb y = (d > 4'd2) && big(d);
      logic z;
      always_comb z = en ? big(d | 4'd4) : 1'b0;
    endmodule
} {c_called HOLD}

# A concurrent assertion in procedural code is checked only when it is reached.
expect_verdicts procedural_concurrent {
    module m (input logic clk, input logic en, input logic a);
      a_en: assume property (@(posedge clk) en |-> a);
      always @(posedge clk) if (en) begin
        p_reached: assert property (a);
        p_reached_false: assert property (!a);
      end
      p_free: assert property (@(posedge clk) a);
    endmodule
} {p_reached HOLD p_reached_false FAIL p_free FAIL}

# Functions see the current value of module variables, also one assigned just before the call.
expect_verdicts function_reads_module_variable {
    module m (input logic clk, input logic [3:0] d, output logic [3:0] q);
      logic [3:0] t;
      function automatic logic [3:0] inc();
        return t + 4'd1;
      endfunction
      always @(posedge clk) begin
        t = d;
        q <= inc();
      end
      p_new: assert property (@(posedge clk) 1'b1 |=> q == $past(d) + 4'd1);
      p_old: assert property (@(posedge clk) 1'b1 |=> q == $past(t) + 4'd1);
    endmodule
} {p_new HOLD p_old FAIL}

# A static local variable keeps its value; an unassigned automatic one holds nothing known.
expect_verdicts local_variables {
    module m (input logic clk, input logic en, input logic [3:0] a, output logic [3:0] y);
      logic [3:0] n;
      always @(posedge clk) begin : blk
        static logic [3:0] c = 4'd0;
        c = c + 4'd1;
        n <= c;
      end
      always_comb begin
        automatic logic [3:0] t;
        if (en) t = a;
        y = t;
      end
      p_stuck: assert property (@(posedge clk) 1'b1 |=> n == 4'd1);
      p_counts: assert property (@(posedge clk) 1'b1 ##1 1'b1 |=> n == $past(n) + 4'd1);
      p_assigned: assert property (@(posedge clk) en |-> y == a);
      p_unassigned: assert property (@(posedge clk) !en |-> y == 4'd0);
    endmodule
} {p_stuck FAIL p_counts HOLD p_assigned HOLD p_unassigned FAIL}

# Gate primitives drive their outputs.
expect_verdicts gates {
    module m (input logic clk, input logic a, input logic b);
      wire y, n;
      nand g1 (y, a, b);
      not  (n, a);
      p_nand: assert property (@(posedge clk) y == !(a && b) && n == !a);
      p_false: assert property (@(posedge clk) y);
    endmodule
} {p_nand HOLD p_false FAIL}

# Nothing to check is not a success.
load_inline no_properties {
    module m (input logic clk, output logic y);
      assign y = clk;
    endmodule
}
if {[prove -depth 3] ne "UNKNOWN"} { error "a design without properties must not pass" }

# What is still unsupported is reported, with its location.
expect_rejected function_side_effect {
    module m (input logic clk, input logic a, output logic y);
      logic [3:0] cnt;
      function automatic logic f(input logic x);
        cnt = cnt + 4'd1;
        return x;
      endfunction
      always @(posedge clk) y <= f(a);
    endmodule
} "declared outside it"

expect_rejected nonblocking_then_blocking {
    module m (input logic clk, input logic [7:0] d, output logic [7:0] q);
      always @(posedge clk) begin
        q[0] <= 1'b0;
        q = d;
      end
    endmodule
} "after a non-blocking assignment"

expect_rejected udp {
    primitive latch_n(output q, input d);
      table 0 : 0; 1 : 1; endtable
    endprimitive
    module m (input logic clk, input logic d, output wire q);
      latch_n u (q, d);
    endmodule
} "unsupported primitive"

expect_rejected switch {
    module m (input logic en, input logic d, output wire q);
      bufif1 u (q, d, en);
    endmodule
} "unsupported primitive"

expect_rejected net_alias {
    module m (input wire a, output wire b);
      wire c;
      alias b = c;
      assign c = a;
    endmodule
} "unsupported module item"

expect_rejected error_in_child {
    module child (input logic en, input logic d, output logic q);
      always_latch if (en) q = d;
    endmodule
    module m (input logic en, input logic d, output logic q);
      child u (.*);
    endmodule
} "always_latch"

regression_done
