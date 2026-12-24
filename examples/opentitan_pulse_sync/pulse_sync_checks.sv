// SPDX-License-Identifier: MIT
//
// OpenTitan's prim_pulse_sync (unmodified) with three versions of its check that the source does
// not send a pulse while the previous one is still on its way:
//   now    SrcPulseCheck_M as it is in the file today
//   before the same assertion before commit 6241a0811493 (copied, Apache License 2.0)
//   level  a possible replacement
module pulse_sync_checks (
    input  logic clk_src, clk_dst, rst_n, src_pulse,
    output logic dst_pulse,
    output logic fires_now, fires_before, fires_level
);
  prim_pulse_sync dut (
      .clk_src_i(clk_src), .rst_src_ni(rst_n), .src_pulse_i(src_pulse),
      .clk_dst_i(clk_dst), .rst_dst_ni(rst_n), .dst_pulse_o(dst_pulse));

  assign fires_now = src_pulse && dut.src_active_flag_q;

  logic src_active_flag;
  always_ff @(posedge clk_src or negedge dst_pulse or negedge rst_n) begin
    if (!rst_n) begin
      src_active_flag <= '0;
    end else if (!dst_pulse && src_active_flag) begin
      src_active_flag <= '0;
    end else if (src_pulse) begin
      src_active_flag <= 1'b1;
    end
  end
  assign fires_before = src_pulse && src_active_flag;

  // The two levels differ from the source pulse until the end of the destination pulse.
  wire in_flight = dut.src_level != dut.dst_level_q;
  assign fires_level = src_pulse && in_flight;
endmodule
