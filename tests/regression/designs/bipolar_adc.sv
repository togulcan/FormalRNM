// SPDX-License-Identifier: MIT
// Bipolar ADC exercising signed $rtoi() truncation TOWARD ZERO (not floor).
module bipolar_adc (
    input  logic              clk,
    input  logic              rst_n,
    input  real               vin,
    output logic signed [3:0] code
);
  always_comb begin
    code = 4'($rtoi(vin * 2.0));
  end

`ifdef FORMAL
  always_comb begin
    assume (vin >= -1.5 && vin <= 1.5);
  end

  // Expected HOLD: vin in (-0.5, +0.5) => vin*2 in (-1.0, +1.0) => truncates to 0
  p_deadzone_around_zero: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin > -0.5 && vin < 0.5) |-> (code == 4'sd0)
  );

  // Expected HOLD: vin in (-1.0, -0.5] => vin*2 in (-2.0, -1.0] => truncates to -1 (NOT -2!)
  p_neg_truncates_toward_zero: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin > -1.0 && vin <= -0.5) |-> (code == -4'sd1)
  );

  // Expected FAIL: floor semantics would claim vin == -0.25 gives -1, but $rtoi gives 0
  p_wrong_floor_semantics: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin < 0.0) |-> (code < 4'sd0)
  );
`endif
endmodule
