// SPDX-License-Identifier: MIT
// SV-RNM Regression Design 44: Overlapping request/acknowledge handshake
// exercising `req |-> ##[1:2] ack`, overlapping consecutive `req` pulses,
// `req |=> ##1 ack`, standalone `assert property (##2 ready)`, and `$changed(vout)`.

module sva_window_liveness (
    input  logic clk,
    input  logic rst_n,
    input  logic req,
    input  logic fast_mode,
    output logic ack,
    output logic ack_single_slot_bug,
    output logic ready,
    output real  vout
);
  logic pend1, pend2;
  logic [1:0] boot_cnt;
  logic slot_busy;

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      pend1     <= 1'b0;
      pend2     <= 1'b0;
      boot_cnt  <= 2'd0;
      slot_busy <= 1'b0;
      vout      <= 0.0;
    end else begin
      pend1 <= req;
      pend2 <= pend1;
      if (boot_cnt < 2'd2)
        boot_cnt <= boot_cnt + 2'd1;

      // Deliberately buggy 1-slot responder: when busy it outputs ack and clears,
      // dropping any new req arriving on the same cycle.
      if (slot_busy)
        slot_busy <= 1'b0;
      else if (req)
        slot_busy <= 1'b1;

      if (ack)
        vout <= fast_mode ? 1.8 : 1.2;
    end
  end

  always_comb begin
    ack = fast_mode ? pend1 : pend2;
    ack_single_slot_bug = slot_busy;
    ready = (boot_cnt == 2'd2);
  end

`ifdef FORMAL
  // Every request (even back-to-back overlapping requests) is acknowledged in [1:2] cycles.
  p_req_ack_window_pass: assert property (@(posedge clk) disable iff (!rst_n)
      req |-> ##[1:2] ack);

  // Overlapping consecutive requests expose the 1-slot bug: req at t=0 sets slot_busy at t=1
  // (acking t=0's req), but a second req at t=1 is dropped, so no ack occurs at t=2 or t=3!
  p_overlap_bug_caught_fail: assert property (@(posedge clk) disable iff (!rst_n)
      req |-> ##[1:2] ack_single_slot_bug);

  // Non-overlapped fixed delay `req |=> ##1 ack` requires ack strictly at cycle +2;
  // fails when fast_mode == 1 (ack arrives at cycle +1 instead).
  p_req_ack_fixed2_fail: assert property (@(posedge clk) disable iff (!rst_n)
      req |=> ##1 ack);

  // Standalone sequence assertion: ready is guaranteed high from cycle 2 onward (after reset).
  p_standalone_delay2_pass: assert property (@(posedge clk) disable iff (!rst_n)
      ##2 ready);

  // Tighter standalone delay fails at cycle 1 (boot_cnt is only 1).
  p_standalone_delay1_fail: assert property (@(posedge clk) disable iff (!rst_n)
      ##1 ready);

  // Cover fast and slow handshakes.
  c_fast_hs: cover property (@(posedge clk) disable iff (!rst_n)
      req ##1 ack);
  c_slow_hs: cover property (@(posedge clk) disable iff (!rst_n)
      req ##2 ack);
  c_vout_changed: cover property (@(posedge clk) disable iff (!rst_n)
      $changed(vout));

  a_hold_mode: assume property (@(posedge clk) disable iff (!rst_n)
      (pend1 || pend2) |-> $stable(fast_mode));
`endif
endmodule
