// SPDX-License-Identifier: MIT
// Tasks and void functions with side effects, functions reading module variables, locals that
// keep their value between executions, and bit-counting system functions.
module tasks_and_locals (
    input  logic              clk,
    input  logic              rst_n,
    input  logic        [7:0] d,
    input  logic              en,
    output logic        [7:0] acc,
    output logic        [7:0] peak,
    output logic        [3:0] calls,
    output logic        [7:0] seen,
    output logic        [7:0] comb,
    output logic        [3:0] ones,
    output logic              hot,
    output logic              hot0
);
  logic [7:0] scratch;

  task automatic accumulate(input logic [7:0] x, output logic [7:0] total);
    if (x[0]) total = acc + x;
    else total = acc - x;
  endtask

  function automatic logic [7:0] above_scratch(input logic [7:0] x);
    return x + scratch;  // sees the value assigned just before the call
  endfunction

  task automatic split(input logic [7:0] x, input logic inc, output logic [3:0] hi, output logic [3:0] lo);
    hi = x[7:4];
    lo = x[3:0];
    if (inc) lo = lo + 4'd1;
  endtask

  logic [7:0] next_acc;
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin
      acc     = 8'd3;
      peak    = 8'd0;
      scratch = 8'd0;
      seen    = 8'd0;
    end else begin
      accumulate(d, next_acc);
      acc     = next_acc;
      scratch = d ^ 8'h55;
      seen    = above_scratch(8'd1);
      if (acc > peak) peak = acc;
    end

  initial calls = 4'd0;
  always @(posedge clk) begin : counter
    static logic [3:0] n = 4'd5;
    if (en) n = n + 4'd3;
    calls <= n;
  end

  logic [3:0] hi, lo;
  always_comb begin
    split(d, en, hi, lo);
    comb = {lo, hi};
  end

  assign ones = 4'($countones(d));
  assign hot  = $onehot(d);
  assign hot0 = $onehot0(d);
endmodule
