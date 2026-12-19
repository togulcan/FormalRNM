// SPDX-License-Identifier: MIT
// Hysteretic bang-bang buck converter PWM controller.
module buck_pwm #(
    parameter real V_LOW  = 1.15,
    parameter real V_HIGH = 1.25,
    parameter real DV_UP  = 0.15,
    parameter real DV_DN  = 0.10
) (
    input  logic clk,
    input  logic rst_n,
    output logic pwm_on,
    output real  vout
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      pwm_on <= 1'b1;
      vout   <= 1.20;
    end else begin
      if (pwm_on)
        vout <= vout + DV_UP;
      else
        vout <= vout - DV_DN;

      if (vout < V_LOW)
        pwm_on <= 1'b1;
      else if (vout > V_HIGH)
        pwm_on <= 1'b0;
    end
  end

`ifdef FORMAL
  // Expected HOLD: controller never exceeds 1.55 V (1.20 -> 1.35 -> 1.50 -> 1.40 -> ...)
  p_ovp_ceiling: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout <= 1.55)
  );

  // Expected HOLD: controller stays above 0.90 V floor
  p_uvp_floor: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout >= 0.90)
  );

  // Expected FAIL: 1-cycle control delay allows overshoot above 1.30 V (hits 1.35 V at cycle 1)
  p_tight_ripple: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout <= 1.30)
  );
`endif
endmodule
