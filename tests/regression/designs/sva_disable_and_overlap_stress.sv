// SPDX-License-Identifier: MIT
// Stress Regression: SVA temporal corner cases — mid-flight `disable iff (!rst_n)`,
// 3-tick `$past(v, 3)` history guarding, zero-delay `##0` / `##[0:2]`, deep
// overlapping windows `##[2:5]`, and `$rose ##1 $stable ##1 $fell` sequences.

module sva_disable_and_overlap_stress (
    input  logic clk,
    input  logic rst_n,
    input  logic req,
    input  logic arm,
    output logic req_comb,
    output logic ack_d1,
    output logic ack_d2,
    output logic ack_d3,
    output logic ack_buggy_deep,
    output logic pulse2_detected,
    output real  v_ramp
);
  logic d1, d2, d3;
  logic arm_d1, arm_d2, arm_d3;
  logic [2:0] buggy_timer;

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      d1          <= 1'b0;
      d2          <= 1'b0;
      d3          <= 1'b0;
      arm_d1      <= 1'b0;
      arm_d2      <= 1'b0;
      arm_d3      <= 1'b0;
      buggy_timer <= 3'd0;
      v_ramp      <= 0.0;
    end else begin
      d1     <= req;
      d2     <= d1;
      d3     <= d2;
      arm_d1 <= arm;
      arm_d2 <= arm_d1;
      arm_d3 <= arm_d2;
      v_ramp <= v_ramp + 0.25;

      // Single-timer responder (delay 3): drops any overlapping req while busy.
      if (buggy_timer > 3'd0)
        buggy_timer <= buggy_timer - 3'd1;
      else if (req)
        buggy_timer <= 3'd3;
    end
  end

  always_comb begin
    req_comb        = req;
    ack_d1          = d1;
    ack_d2          = d2;
    ack_d3          = d3;
    ack_buggy_deep  = (buggy_timer == 3'd1);
    // Detects 2-cycle high pulse on `arm`: (!arm_d3 && arm_d2 && arm_d1 && !arm)
    // registered 1 cycle later => checks arm pattern ending at cycle t-1.
    pulse2_detected = (!arm_d3 && arm_d2 && arm_d1 && !arm);
  end

`ifdef FORMAL
  // 1. Mid-flight `disable iff (!rst_n)` must cleanly abort pending 3-cycle obligation.
  p_delay3_with_reset: assert property (@(posedge clk) disable iff (!rst_n)
      req |-> ##3 ack_d3);

  // 2. Zero-delay corner cases: `##0`, `##[0:2]`, and `|=> ##0`.
  p_zero_delay: assert property (@(posedge clk) disable iff (!rst_n)
      req |-> ##0 req_comb);
  p_zero_to_2: assert property (@(posedge clk) disable iff (!rst_n)
      req |-> ##[0:2] ack_d2);
  p_nonov_zero: assert property (@(posedge clk) disable iff (!rst_n)
      req |=> ##0 ack_d1);

  // 3. Multi-tick `$past(v_ramp, 3)`: never misfires on cycles 0,1,2 (no history yet). History
  //    is kept through reset, so the 3-cycle delta needs 3 previous cycles out of reset.
  p_past3_ramp_delta: assert property (@(posedge clk) disable iff (!rst_n)
      ($past(rst_n, 1) && $past(rst_n, 2) && $past(rst_n, 3))
      |-> (v_ramp - $past(v_ramp, 3)) == 0.75);

  // 4. Deep overlapping window [2:5]: exact pipeline passes even with back-to-back reqs.
  p_deep_window_pass: assert property (@(posedge clk) disable iff (!rst_n)
      req |-> ##[2:5] ack_d3);

  // 5. Deep overlapping window [2:5]: single-timer responder drops overlapping req (FAIL).
  p_deep_overlap_bug_fail: assert property (@(posedge clk) disable iff (!rst_n)
      req |-> ##[2:5] ack_buggy_deep);

  // 6. Chained `$rose` + `$stable` + `$fell` sequence antecedent.
  p_pulse2_seq_pass: assert property (@(posedge clk) disable iff (!rst_n)
      ($rose(arm) ##1 $stable(arm) ##1 $fell(arm)) |-> pulse2_detected);

  // 7. Cover multi-edge sequence with reset freedom.
  c_pulse2_seq: cover property (@(posedge clk) disable iff (!rst_n)
      ($rose(arm) ##1 $stable(arm) ##1 $fell(arm)) ##0 pulse2_detected);
`endif
endmodule
