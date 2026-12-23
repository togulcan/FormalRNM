// SPDX-License-Identifier: MIT
// Two independent clocks with a toggle synchronizer and separate resets.
module two_clocks_cdc (
    input  logic       clk_a,
    input  logic       clk_b,
    input  logic       rst_a_n,
    input  logic       rst_b,
    input  logic       send,
    output logic       tog,
    output logic [2:0] sync,
    output logic       pulse,
    output logic [3:0] n_sent,
    output logic [3:0] n_recv
);
  always_ff @(posedge clk_a or negedge rst_a_n)
    if (!rst_a_n) begin
      tog    <= 1'b0;
      n_sent <= 4'd0;
    end else if (send) begin
      tog    <= ~tog;
      n_sent <= n_sent + 4'd1;
    end
  always_ff @(posedge clk_b or posedge rst_b)
    if (rst_b) sync <= 3'd0;
    else sync <= {sync[1:0], tog};
  assign pulse = sync[2] ^ sync[1];
  always_ff @(posedge clk_b)
    if (rst_b) n_recv <= 4'd0;
    else if (pulse) n_recv <= n_recv + 4'd1;
endmodule
