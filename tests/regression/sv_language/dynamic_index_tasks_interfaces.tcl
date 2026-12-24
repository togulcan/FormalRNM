# SPDX-License-Identifier: MIT
# Signal-valued indices into vectors and memories, tasks, interfaces with modports, bit-counting
# functions, and integer powers of reals.

source [file join [file dirname [info script]] .. common.tcl]

expect_verdicts register_file {
    module m (input logic clk, input logic we, input logic [1:0] wa, input logic [1:0] ra,
              input logic [7:0] wd, output logic [7:0] rd);
      logic [7:0] mem[4];
      assign rd = mem[ra];
      always_ff @(posedge clk) if (we) mem[wa] <= wd;
      p_read_back: assert property (@(posedge clk) we && 1'b1 |=> mem[$past(wa)] == $past(wd));
      p_others: assert property (@(posedge clk)
          we && ra != wa ##1 ra == $past(ra) |-> rd == $past(rd));
      p_others_false: assert property (@(posedge clk) we ##1 ra == $past(ra) |-> rd == $past(rd));
      p_hold: assert property (@(posedge clk) !we ##1 ra == $past(ra) |-> rd == $past(rd));
    endmodule
} {p_read_back HOLD p_others HOLD p_others_false FAIL p_hold HOLD} 3

expect_verdicts outside_the_array {
    module m (input logic clk, input logic [2:0] i, input logic [7:0] d, input logic [3:0] v);
      logic [7:0] mem[0:4];
      logic [7:0] rd;
      logic b;
      always_ff @(posedge clk) begin
        mem[0] <= 8'd1;
        mem[i] <= d;
      end
      assign rd = mem[i];
      assign b = v[i];
      p_no_wrap: assert property (@(posedge clk) i >= 3'd5 |=> mem[0] == 8'd1);
      p_unknown: assert property (@(posedge clk) i >= 3'd5 |-> rd == 8'd0);
      p_unknown_bit: assert property (@(posedge clk) i[2] |-> !b);
      p_inside: assert property (@(posedge clk) i == 3'd2 |-> rd == mem[2] && b == v[2]);
    endmodule
} {p_no_wrap HOLD p_unknown FAIL p_unknown_bit FAIL p_inside HOLD} 3

expect_verdicts dynamic_reals {
    module m (input logic clk, input logic [1:0] sel, input real a, input real b);
      real tap[3:0];
      real y;
      always_comb begin
        for (int i = 0; i < 4; i++) tap[i] = a + b * i;
        y = tap[sel];
      end
      p_line: assert property (@(posedge clk) sel == 2'd3 |-> y == a + 3.0 * b);
      p_line_false: assert property (@(posedge clk) sel == 2'd3 |-> y == a + 2.0 * b);
      p_pow: assert property (@(posedge clk) 2.0 ** 3 == 8.0 && 2.0 ** -1 == 0.5);
    endmodule
} {p_line HOLD p_line_false FAIL p_pow HOLD} 3

expect_verdicts tasks {
    module m (input logic clk, input logic [3:0] d, output logic [3:0] q, output logic [3:0] r);
      task automatic clip(input logic [3:0] x, output logic [3:0] y, inout logic [3:0] count);
        if (x > 4'd9) begin
          y = 4'd9;
          count = count + 4'd1;
          return;
        end
        y = x;
      endtask
      logic [3:0] hits = 4'd0;
      function automatic void store(input logic [3:0] x);
        r = x;
      endfunction
      always @(posedge clk) begin
        logic [3:0] t;
        clip(d, t, hits);
        q <= t;
        store(t + 4'd1);
      end
      p_clip: assert property (@(posedge clk) 1'b1 |=> q == ($past(d) > 9 ? 4'd9 : $past(d)));
      p_store: assert property (@(posedge clk) 1'b1 |=> r == q + 4'd1);
      p_count: assert property (@(posedge clk) 1'b1 |=> hits == $past(hits) + ($past(d) > 9));
      p_no_return: assert property (@(posedge clk) 1'b1 |=> q <= 4'd8);
    endmodule
} {p_clip HOLD p_store HOLD p_count HOLD p_no_return FAIL} 4

expect_verdicts interfaces {
    interface sar_if (input logic clk);
      logic       start;
      logic [3:0] code;
      real        level;
      modport dut (input clk, start, level, output code);
      modport tb (input clk, code, output start, level);
    endinterface
    module quant (sar_if.dut bus);
      always_comb begin
        bus.code = 4'd0;
        if (bus.start)
          for (int i = 1; i < 16; i++) if (bus.level >= i) bus.code = i[3:0];
      end
    endmodule
    module m (input logic clk, input logic go, input real vin);
      sar_if ch[1:0] (.clk(clk));
      quant u0 (.bus(ch[0]));
      quant u1 (.bus(ch[1]));
      assign ch[0].start = go;
      assign ch[1].start = 1'b1;
      assign ch[0].level = vin;
      assign ch[1].level = vin + 1.0;
      p_order: assert property (@(posedge clk) ch[1].code >= ch[0].code);
      p_idle: assert property (@(posedge clk) !go |-> ch[0].code == 4'd0);
      p_false: assert property (@(posedge clk) ch[1].code > ch[0].code);
    endmodule
} {p_order HOLD p_idle HOLD p_false FAIL} 3

expect_verdicts counting {
    module m (input logic clk, input logic [4:0] v);
      function automatic logic [2:0] ones(input logic [4:0] x);
        ones = 3'd0;
        for (int i = 0; i < 5; i++) ones += 3'(x[i]);
      endfunction
      p_ones: assert property (@(posedge clk) $countones(v) == ones(v));
      p_onehot: assert property (@(posedge clk) $onehot(v) == (ones(v) == 3'd1));
      p_onehot0: assert property (@(posedge clk) $onehot0(v) == (ones(v) <= 3'd1));
      p_differ: assert property (@(posedge clk) $onehot(v) == $onehot0(v));
      p_clog2: assert property (@(posedge clk) $clog2(33) == 6 && $bits(v) == 5);
    endmodule
} {p_ones HOLD p_onehot HOLD p_onehot0 HOLD p_differ FAIL p_clog2 HOLD} 2

expect_rejected large_memory {
    module m (input logic clk, input logic [12:0] a, input logic d, output logic q);
      logic mem[8192];
      always_ff @(posedge clk) mem[a] <= d;
      assign q = mem[a];
    endmodule
} "1024"

expect_rejected break_statement {
    module m (input logic clk, input logic [3:0] d, output logic [3:0] q);
      always_comb begin
        q = 4'd0;
        for (int i = 0; i < 4; i++) begin
          if (d[i]) break;
          q = q + 4'd1;
        end
      end
    endmodule
} "unsupported statement"

regression_done
