# SPDX-License-Identifier: MIT
# Named properties and sequences, nested sequences, and consecutive repetition. A pipeline makes
# the exact cycle of every match known, so that off-by-one errors flip a verdict.

source [file join [file dirname [info script]] .. common.tcl]

expect_verdicts named {
    module m (input logic clk, input logic rst, input logic a, output logic [3:0] d);
      initial d = 4'd0;
      always_ff @(posedge clk) d <= rst ? 4'd0 : {d[2:0], a};
      default disable iff (rst);

      sequence s_pair(x, y, int n = 1);
        x ##n y;
      endsequence
      property p_delayed(logic req, logic ack, int n);
        @(posedge clk) req |-> ##n ack;
      endproperty
      property p_guarded;
        @(posedge clk) disable iff (rst) s_pair(a, a) |=> d[1:0] == 2'b11;
      endproperty

      p1: assert property (p_delayed(a, d[0], 1));
      p2: assert property (p_delayed(a, d[1], 2));
      p2_early: assert property (p_delayed(a, d[1], 1));
      p3: assert property (p_guarded);
      p4: assert property (@(posedge clk) s_pair(a, !a) |=> d[1:0] == 2'b10);
      p4_swapped: assert property (@(posedge clk) s_pair(a, !a) |=> d[1:0] == 2'b01);
      p5: assert property (@(posedge clk) s_pair(a, a, 2) |=> d[0] && d[2]);
      p6: assert property (@(posedge clk) a |=> s_pair(d[0], d[1]));
      p6_early: assert property (@(posedge clk) a |-> s_pair(d[0], d[1]));
      c1: cover property (@(posedge clk) s_pair(a, a, 3));
      c2: cover property (@(posedge clk) s_pair(d[3], !d[0] && d[1], 0));
      c3: cover property (@(posedge clk) s_pair(a, !d[0], 1));
    endmodule
} {
    p1 HOLD p2 HOLD p2_early FAIL p3 HOLD p4 HOLD p4_swapped FAIL p5 HOLD p6 HOLD p6_early FAIL
    c1 COVERED c2 COVERED c3 UNREACHABLE
} 7

expect_verdicts nested_and_repeated {
    module m (input logic clk, input logic a, input logic b, output logic [4:0] d);
      initial d = 5'd0;
      always_ff @(posedge clk) d <= {d[3:0], a};

      n1: assert property (@(posedge clk) a ##1 (a ##1 !a) |=> d[2:0] == 3'b110);
      n1_false: assert property (@(posedge clk) a ##1 (a ##1 !a) |=> d[2:0] == 3'b011);
      n2: assert property (@(posedge clk) (a ##1 !a) ##2 (a ##1 a) |=> d == 5'b10011
                                          || d == 5'b10111);
      n3: assert property (@(posedge clk) a |=> (d[0] ##1 (d[1] ##1 d[2])));
      n3_false: assert property (@(posedge clk) a |=> (d[0] ##1 (d[1] ##1 d[1])));

      r1: assert property (@(posedge clk) a[*3] |=> d[2:0] == 3'b111);
      r1_false: assert property (@(posedge clk) a[*2] |=> d[2:0] == 3'b111);
      r2: assert property (@(posedge clk) !a ##1 a[*1:3] ##1 !a |=> !d[0] && d[1] && d[4:1] != 4'hF);
      r2_false: assert property (@(posedge clk) !a ##1 a[*1:3] ##1 !a |=> d[2:1] == 2'b01);
      r3: assert property (@(posedge clk) (a ##1 !a)[*2] |=> d[3:0] == 4'b1010);
      r3_false: assert property (@(posedge clk) (a ##1 !a)[*2] |=> d[3:0] == 4'b0101);
      r4: assert property (@(posedge clk) a[*2] |=> (d[1] && d[0])[*1]);
      r5: assert property (@(posedge clk) a[*4] |-> d[2:0] == 3'b111);
      r5_false: assert property (@(posedge clk) a |=> d[0][*2]);

      w1: assert property (@(posedge clk) a ##1 b |-> d[0]);
      w2_false: assert property (@(posedge clk) a |-> ##[1:2] !d[0]);
      w3: assert property (@(posedge clk) a |-> ##1 d[0] ##[0:2] d[0]);
      cr1: cover property (@(posedge clk) a[*5]);
      cr2: cover property (@(posedge clk) (a ##1 !a)[*2:3]);
      cr3: cover property (@(posedge clk) a[*2] ##0 !d[0]);
    endmodule
} {
    n1 HOLD n1_false FAIL n2 HOLD n3 HOLD n3_false FAIL
    r1 HOLD r1_false FAIL r2 HOLD r2_false FAIL r3 HOLD r3_false FAIL r4 HOLD r5 HOLD r5_false FAIL
    w1 HOLD w2_false FAIL w3 HOLD cr1 COVERED cr2 COVERED cr3 UNREACHABLE
} 8

foreach {tag prop expected} {
    goto        {a[->2] |=> b}                      "non-consecutive"
    nonconsec   {a[=2] |=> b}                       "non-consecutive"
    unbounded   {a[*1:$] |=> b}                     "unbounded"
    empty       {a[*0:2] ##1 b |=> b}               "may be empty"
    throughout  {(a throughout (b ##1 b)) |=> b}    "supported"
    eventually  {a |-> s_eventually b}              "supported"
    mid_range   {a |-> ##[1:2] b ##1 a}             "only before the last"
    implies_rep {a[*2] implies b}                   "'implies' with a sequence"
    rep_range   {a |-> b[*1:2]}                     "ranged repetition"
} {
    expect_rejected $tag "
        module m (input logic clk, input logic a, input logic b);
          p: assert property (@(posedge clk) $prop);
        endmodule
    " $expected
}
expect_rejected local_variable {
    module m (input logic clk, input logic a, input logic [3:0] d, input logic [3:0] q);
      property p_data;
        logic [3:0] v;
        @(posedge clk) (a, v = d) |=> q == v;
      endproperty
      p: assert property (p_data);
    endmodule
} "local variables"

regression_done
