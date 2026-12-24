// SPDX-License-Identifier: MIT
// Reduction operators, logical implication, power and shift corner cases, indexed part-selects.
module reductions_and_selects (
    input  logic               clk,
    input  logic               rst_n,
    input  logic        [ 4:0] a,
    input  logic signed [ 4:0] b,
    input  logic        [ 2:0] n,
    output logic        [ 5:0] red,
    output logic        [ 1:0] imp,
    output logic        [15:0] pad,
    output logic signed [ 7:0] shr,
    output logic        [ 7:0] shl,
    output logic        [ 7:0] ones,
    output logic        [ 3:0] mux,
    output logic signed [ 7:0] div,
    output logic signed [ 7:0] rem,
    output logic        [15:0] q
);
  assign red  = {&a, |a, ^a, ~&a, ~|a, ~^a};
  assign imp  = {(a > 5'd9) -> (b > 5'sd0), (a > 5'd9) <-> (b > 5'sd0)};
  assign pad  = {{3{a[1:0]}}, +b, {2{1'b1, n[0]}}, a[4]};
  assign shr  = b >>> n;
  assign shl  = a << n;
  assign ones = 8'(a[0]) + 8'(a[1]) + 8'(&b[2:0]);
  assign mux  = n[2] ? a[4-:4] : a[1+:4];
  assign div  = b / 5'sd3;
  assign rem  = b % 5'sd3;

  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) q <= 16'd1;
    else begin
      q[0+:8] <= q[8+:8] ^ pad[7:0];
      q[15-:8] <= {q[0], q[7:1]} + 8'(n);
    end
endmodule
