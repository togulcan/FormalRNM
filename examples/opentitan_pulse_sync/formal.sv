// SPDX-License-Identifier: MIT
module pulse_sync_formal (input logic clk_src, clk_dst, rst_n, src_pulse);
  logic dst_pulse, fires_now, fires_before, fires_level;
  pulse_sync_checks u (.*);

  // What happened since the reset.
  logic [1:0] sent, received;
  logic       fired;
  always_ff @(posedge clk_src or negedge rst_n)
    if (!rst_n) begin
      sent <= '0; fired <= 1'b0;
    end else begin
      if (src_pulse && sent != 3) sent <= sent + 1;
      if (fires_now) fired <= 1'b1;
    end
  always_ff @(posedge clk_dst or negedge rst_n)
    if (!rst_n) received <= '0;
    else if (dst_pulse && received != 3) received <= received + 1;

  // Proven: the flag of SrcPulseCheck_M is never set before the destination pulse.
  a_flag_only_in_dst_pulse: assert property (@(posedge clk_src) disable iff (!rst_n)
      u.dut.src_active_flag_q |-> dst_pulse);

  // Proven: the assertion never fires on the second pulse after a reset, however early it comes.
  a_second_pulse_never_flagged: assert property (@(posedge clk_src) disable iff (!rst_n)
      fires_now |-> sent >= 2);

  // Fails: the assertion does not fire on every pulse that comes too early.
  a_early_pulse_is_flagged: assert property (@(posedge clk_src) disable iff (!rst_n)
      src_pulse && u.in_flight |-> u.dut.src_active_flag_q);

  // Reachable: two pulses sent, none on its way any more, none received, and no assertion fired.
  c_lost_silently: cover property (@(posedge clk_src) disable iff (!rst_n)
      sent == 2 && received == 0 && !fired && !dst_pulse && !u.in_flight &&
      u.dut.prim_flop_2sync.intq == u.dut.src_level && u.dut.dst_level == u.dut.src_level);
endmodule

// With the replacement as the rule for the source, at most one pulse is on its
// way at any time, so none can cancel another.
module pulse_sync_level_formal (input logic clk_src, clk_dst, rst_n, src_pulse);
  logic dst_pulse, fires_now, fires_before, fires_level;
  pulse_sync_checks u (.*);
  always_comb m_rule: assume (!fires_level);

  always_comb a_one_in_flight: assert (
      $onehot0({u.dut.src_level ^ u.dut.prim_flop_2sync.intq,
                u.dut.prim_flop_2sync.intq ^ u.dut.dst_level,
                u.dut.dst_level ^ u.dut.dst_level_q}));
endmodule
