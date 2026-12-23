// SPDX-License-Identifier: MIT
// casez priority, ==? masks, and mixed-sign operands with propagated extension.
module wildcards_and_signs (
    input  logic               clk,
    input  logic               rst_n,
    input  logic        [ 3:0] req,
    input  logic signed [ 7:0] s8,
    input  logic        [12:0] u13,
    output logic        [ 2:0] grant,
    output logic               hit,
    output logic               ge,
    output logic signed [15:0] sum_s,
    output logic        [15:0] sum_u,
    output logic        [15:0] q
);
  always_comb
    casez (req)
      4'b???1: grant = 3'd1;
      4'b??1?: grant = 3'd2;
      4'b?1??: grant = 3'd3;
      4'b1???: grant = 3'd4;
      default: grant = 3'd0;
    endcase

  assign hit   = (req ==? 4'b1?0?);
  assign ge    = (u13 >= s8);
  assign sum_s = s8 + 16'sd5;
  assign sum_u = u13 + s8;

  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) q <= 16'd0;
    else q <= (q + (s8 >>> 1)) ^ {13'd0, grant};
endmodule
