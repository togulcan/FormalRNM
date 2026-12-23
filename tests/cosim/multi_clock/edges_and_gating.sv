// SPDX-License-Identifier: MIT
// Both clock edges, a glitchy AND-gated clock, and a latch-based gate built from flops.
module edges_and_gating (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       en,
    input  logic [3:0] d,
    output logic [3:0] n_rise,
    output logic [3:0] n_fall,
    output logic [3:0] n_any,
    output logic [3:0] n_gated,
    output logic [3:0] n_clean,
    output logic [3:0] cap
);
  logic en_fall, gclk, cclk;
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) n_rise <= 4'd0;
    else n_rise <= n_rise + 4'd1;
  always_ff @(negedge clk or negedge rst_n)
    if (!rst_n) begin
      n_fall  <= 4'd0;
      en_fall <= 1'b0;
    end else begin
      n_fall  <= n_fall + 4'd1;
      en_fall <= en;
    end
  always_ff @(posedge clk or negedge clk or negedge rst_n)
    if (!rst_n) n_any <= 4'd0;
    else n_any <= n_any + 4'd1;
  assign gclk = clk & en;
  assign cclk = clk & en_fall;
  always_ff @(posedge gclk or negedge rst_n)
    if (!rst_n) begin
      n_gated <= 4'd0;
      cap     <= 4'd0;
    end else begin
      n_gated <= n_gated + 4'd1;
      cap     <= d ^ n_rise;
    end
  always_ff @(posedge cclk or negedge rst_n)
    if (!rst_n) n_clean <= 4'd0;
    else n_clean <= n_clean + 4'd1;
endmodule
