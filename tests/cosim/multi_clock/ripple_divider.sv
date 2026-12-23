// SPDX-License-Identifier: MIT
// Registers clocked by registers; one input edge ripples through three stages in one time slot.
// The /2 domain samples data registered on clk by the same edge.
module ripple_divider (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [3:0] d,
    output logic       div2,
    output logic       div4,
    output logic [3:0] q,
    output logic [3:0] q_div2,
    output logic [3:0] q_fall,
    output logic [3:0] n_div4
);
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin
      div2 <= 1'b0;
      q    <= 4'd0;
    end else begin
      div2 <= ~div2;
      q    <= d;
    end
  always_ff @(posedge div2 or negedge rst_n)
    if (!rst_n) begin
      div4   <= 1'b0;
      q_div2 <= 4'd0;
    end else begin
      div4   <= ~div4;
      q_div2 <= q;
    end
  always_ff @(negedge div2 or negedge rst_n)
    if (!rst_n) q_fall <= 4'd0;
    else q_fall <= q + q_div2;
  always_ff @(posedge div4 or negedge rst_n)
    if (!rst_n) n_div4 <= 4'd0;
    else n_div4 <= n_div4 + 4'd1 + {3'd0, div2};
endmodule
