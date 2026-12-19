// SPDX-License-Identifier: MIT
// Closed-loop mixed-signal Automatic Gain Control (AGC) across the $itor BV<->Real bridge.
module digital_agc_loop (
    input  logic       clk,
    input  logic       rst_n,
    input  real        v_ref,
    output logic [2:0] gain,
    output real        v_out
);
  assign v_out = $itor(gain) * 0.25;

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      gain <= 3'd3;
    end else if (v_out < v_ref) begin
      if (gain < 3'd6)
        gain <= gain + 3'd1;
    end else if (v_out > v_ref) begin
      if (gain > 3'd1)
        gain <= gain - 3'd1;
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (v_ref >= 0.0 && v_ref <= 2.0);
  end

  // Expected PROVEN unboundedly (k=1): gain always stays within [1..6]
  p_gain_clamped: assert property (
      @(posedge clk) disable iff (!rst_n)
      (gain >= 3'd1 && gain <= 3'd6)
  );

  // Expected PROVEN unboundedly (k=1) across $itor bridge: 0.25 <= v_out <= 1.50
  p_vout_clamped: assert property (
      @(posedge clk) disable iff (!rst_n)
      (v_out >= 0.25 && v_out <= 1.50)
  );

  // Expected FAIL: gain can climb from 3 -> 4 -> 5 -> 6 (v_out = 1.50 > 1.25) at cycle 3
  p_overtight_vout_cap: assert property (
      @(posedge clk) disable iff (!rst_n)
      (v_out <= 1.25)
  );
`endif
endmodule
