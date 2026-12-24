// SPDX-License-Identifier: MIT
// Concatenations as assignment targets: continuous, combinational, clocked (`=` and `<=`),
// nested, with part-selects, signed parts, compound operators, functions and output ports.
module concat_adder (
    input  logic [3:0] x,
    input  logic [3:0] y,
    output logic [4:0] sum
);
  assign sum = x + y;
endmodule

module concat_targets (
    input  logic              clk,
    input  logic              rst_n,
    input  logic        [3:0] a,
    input  logic        [3:0] b,
    input  logic signed [4:0] s,
    output logic              carry,
    output logic        [3:0] sum,
    output logic              port_c,
    output logic        [3:0] port_s,
    output logic        [7:0] halves,
    output logic              borrow,
    output logic        [3:0] diff,
    output logic signed [2:0] ext_hi,
    output logic signed [7:0] ext_lo,
    output logic        [1:0] n0,
    output logic        [2:0] n1,
    output logic        [2:0] n2,
    output logic        [3:0] swap_a,
    output logic        [3:0] swap_b,
    output logic        [3:0] cnt_hi,
    output logic        [3:0] cnt_lo,
    output logic        [3:0] ones,
    output logic        [3:0] keep
);
  // The addition is evaluated in five bits, so the carry is not lost.
  assign {carry, sum} = a + b;
  concat_adder u_add (.x(a), .y(b), .sum({port_c, port_s}));
  assign {halves[3:0], halves[7:4]} = {a, b} + 8'd3;

  always_comb begin
    {borrow, diff} = a - b;
    // Sign extension of the right-hand side reaches the upper part.
    {ext_hi, ext_lo} = s;
    {n0, {n1, n2}} = {a, b} ^ 8'h5A;
  end

  function automatic logic [3:0] split_sum(input logic [7:0] v);
    logic [3:0] h, l;
    {h, l} = v;
    split_sum = h + l;
  endfunction
  assign ones = split_sum({b, a});

  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin
      {swap_a, swap_b} <= 8'h12;
      {cnt_hi, cnt_lo} <= 8'h0E;
      keep <= 4'd9;
    end else begin
      {swap_a, swap_b} <= {swap_b, swap_a ^ a};
      {cnt_hi, cnt_lo} <= {cnt_hi, cnt_lo} + 8'd1;
      // Only bits 3 and 0 are written; the others hold.
      if (b[0]) {keep[3], keep[0]} <= a[1:0];
    end
endmodule
