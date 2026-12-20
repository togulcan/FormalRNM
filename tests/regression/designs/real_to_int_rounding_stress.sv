// SPDX-License-Identifier: MIT
// Stress Regression: IEEE 1800 `$rtoi` truncation toward zero vs implicit real-to-int
// half-away-from-zero rounding across negative, positive, sub-unit, half-integer,
// and signed 8-bit wraparound boundaries.

module real_to_int_rounding_stress (
    input  logic              clk,
    input  real               v_adc,
    output logic signed [7:0] q_trunc,
    output logic signed [7:0] q_round
);
  always_comb begin
    q_trunc = $rtoi(v_adc);
    q_round = v_adc;
  end

`ifdef FORMAL
  always_comb begin
    a_vadc_range: assume (v_adc >= -130.0 && v_adc <= 130.0);
  end

  // Negative non-half: -3.7 -> trunc -3, round -4.
  p_neg_nonhalf: assert property (@(posedge clk)
      (v_adc == -3.7) |-> (q_trunc == -8'sd3 && q_round == -8'sd4));

  // Negative half-integer: -2.5 -> trunc -2, round -3 (half away from zero!).
  p_neg_half: assert property (@(posedge clk)
      (v_adc == -2.5) |-> (q_trunc == -8'sd2 && q_round == -8'sd3));

  // Positive half-integer: +2.5 -> trunc +2, round +3 (half away from zero!).
  p_pos_half: assert property (@(posedge clk)
      (v_adc == 2.5) |-> (q_trunc == 8'sd2 && q_round == 8'sd3));

  // Sub-unit boundaries around zero: -0.5 -> (0, -1), +0.5 -> (0, +1).
  p_neg_half_unit: assert property (@(posedge clk)
      (v_adc == -0.5) |-> (q_trunc == 8'sd0 && q_round == -8'sd1));
  p_pos_half_unit: assert property (@(posedge clk)
      (v_adc == 0.5) |-> (q_trunc == 8'sd0 && q_round == 8'sd1));

  // Just below half: -0.49 -> (0, 0), +0.49 -> (0, 0).
  p_near_zero_deadzone: assert property (@(posedge clk)
      (v_adc > -0.5 && v_adc < 0.5) |-> (q_trunc == 8'sd0 && q_round == 8'sd0));

  // Signed 8-bit modulo wraparound: 128.0 wraps to -128 (8'h80).
  p_s8_wrap_at_128: assert property (@(posedge clk)
      (v_adc == 128.0) |-> (q_trunc == -8'sd128 && q_round == -8'sd128));

  // Intentional FAIL: q_trunc and q_round differ when |frac(v_adc)| >= 0.5.
  p_trunc_eq_round_fail: assert property (@(posedge clk)
      q_trunc == q_round);

  // Cover hitting negative rounding separation (q_round == q_trunc - 1).
  c_neg_round_diff: cover property (@(posedge clk)
      v_adc < 0.0 && q_round == (q_trunc - 8'sd1));
`endif
endmodule
