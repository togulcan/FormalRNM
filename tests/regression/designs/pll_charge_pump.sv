// SPDX-License-Identifier: MIT
// Simplified PLL charge-pump integrator with rail clamping [0.0 V, 2.0 V].
module pll_charge_pump #(
    parameter real V_STEP = 0.10,
    parameter real V_MAX  = 2.00
) (
    input  logic clk,
    input  logic rst_n,
    input  logic up,
    input  logic dn,
    output real  vctrl
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      vctrl <= 0.0;
    end else if (up && !dn) begin
      if (vctrl + V_STEP > V_MAX)
        vctrl <= V_MAX;
      else
        vctrl <= vctrl + V_STEP;
    end else if (dn && !up) begin
      if (vctrl - V_STEP < 0.0)
        vctrl <= 0.0;
      else
        vctrl <= vctrl - V_STEP;
    end
  end

`ifdef FORMAL
  // Expected HOLD: charge pump output is always clamped within [0.0, 2.0]
  p_clamped_rails: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vctrl >= 0.0 && vctrl <= V_MAX)
  );

  // Expected HOLD: simultaneous up & dn (or neither) holds vctrl unchanged
  p_balanced_holds: assert property (
      @(posedge clk) disable iff (!rst_n)
      (up == dn) |=> (vctrl == $past(vctrl))
  );

  // Expected HOLD at depth <= 5 (cycles 0..4: max is 0.40 < 0.50)
  // Expected FAIL at depth >= 6 (cycle 5: reaches 0.50)
  p_below_0v50: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vctrl < 0.50)
  );
`endif
endmodule
