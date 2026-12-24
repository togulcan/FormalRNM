// SPDX-License-Identifier: MIT
//
// Pulse synchronizer. At most one pulse is on its way, so the parities of the sent and the received
// pulses tell whether there is one.
module pulse_parity (input logic clk_src, clk_dst, rst_n, src_pulse);
  logic src_level, sync1, dst_level, dst_level_q, odd_sent, odd_received;
  wire dst_pulse = dst_level ^ dst_level_q;
  always_ff @(posedge clk_src or negedge rst_n)
    if (!rst_n) begin
      src_level <= 1'b0; odd_sent <= 1'b0;
    end else begin
      src_level <= src_level ^ src_pulse; odd_sent <= odd_sent ^ src_pulse;
    end
  always_ff @(posedge clk_dst or negedge rst_n)
    if (!rst_n) begin
      sync1 <= 1'b0; dst_level <= 1'b0; dst_level_q <= 1'b0; odd_received <= 1'b0;
    end else begin
      sync1 <= src_level; dst_level <= sync1; dst_level_q <= dst_level;
      odd_received <= odd_received ^ dst_pulse;
    end
  always_comb m_no_early_pulse: assume (!(src_pulse && src_level != dst_level_q));
  a_one_in_flight: assert property (@(posedge clk_src) disable iff (!rst_n)
      $countones({src_level ^ sync1, sync1 ^ dst_level, dst_level ^ dst_level_q}) ==
      (odd_sent ^ odd_received));
endmodule
