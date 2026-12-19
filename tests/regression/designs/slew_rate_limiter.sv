// SPDX-License-Identifier: MIT
// Discrete-time analog slew-rate limiter with $past() verification.
module slew_rate_limiter #(
    parameter real MAX_STEP = 0.20
) (
    input  logic clk,
    input  logic rst_n,
    input  real  vin,
    output real  vout
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      vout <= 0.0;
    end else if (vin > vout + MAX_STEP) begin
      vout <= vout + MAX_STEP;
    end else if (vin < vout - MAX_STEP) begin
      vout <= vout - MAX_STEP;
    end else begin
      vout <= vin;
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (vin >= 0.0 && vin <= 1.8);
  end

  // Expected HOLD: output never changes by more than MAX_STEP per cycle
  p_slew_respected: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout - $past(vout) <= MAX_STEP && $past(vout) - vout <= MAX_STEP)
  );

  // Expected HOLD: output stays within input rail bounds [0.0, 1.8]
  p_within_rails: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout >= 0.0 && vout <= 1.8)
  );

  // Expected FAIL: output cannot jump immediately to vin on large step
  p_instant_tracking: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin >= 1.0) |=> (vout >= 1.0)
  );
`endif
endmodule
