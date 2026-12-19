// SPDX-License-Identifier: MIT
// Ideal 3-bit ADC quantizer exercising $rtoi() truncation toward zero.
module adc_quantizer (
    input  logic       clk,
    input  logic       rst_n,
    input  real        vin,
    output logic [2:0] code
);
  always_comb begin
    if (vin < 0.0)
      code = 3'd0;
    else if (vin >= 1.75)
      code = 3'd7;
    else
      code = 3'($rtoi(vin * 4.0));
  end

`ifdef FORMAL
  always_comb begin
    assume (vin >= 0.0 && vin <= 2.0);
  end

  // Expected HOLD: vin < 0.25 V always quantizes to code 0
  p_zero_bin: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin < 0.25) |-> (code == 3'd0)
  );

  // Expected HOLD: vin >= 1.75 V saturates at full scale (code 7)
  p_full_scale: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin >= 1.75) |-> (code == 3'd7)
  );

  // Expected HOLD: vin in [0.50, 0.75) maps to code 2
  p_bin_two: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin >= 0.50 && vin < 0.75) |-> (code == 3'd2)
  );

  // Expected FAIL: vin == 0.49 truncates to 1 (not 2; tests truncation vs rounding)
  p_claims_rounding: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin >= 0.40) |-> (code >= 3'd2)
  );
`endif
endmodule
