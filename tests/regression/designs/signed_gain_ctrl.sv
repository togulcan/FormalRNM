// SPDX-License-Identifier: MIT
// Signed digital gain code bridged to analog real output via $itor().
module signed_gain_ctrl (
    input  logic              clk,
    input  logic              rst_n,
    input  logic signed [3:0] gain_code, // [-8 .. +7]
    output logic signed [3:0] half_code,
    output real               vout,
    output logic              is_neg
);
  always_comb begin
    half_code = gain_code >>> 1;
    vout      = $itor(gain_code) * 0.1;
    is_neg    = (vout < 0.0);
  end

`ifdef FORMAL
  // Expected HOLD: 4-bit signed value is in [-8, 7] => vout in [-0.8, 0.7]
  p_vout_bounds: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout >= -0.8 && vout <= 0.7)
  );

  // Expected HOLD: negative vout iff MSB of signed gain_code is 1
  p_neg_matches_sign_bit: assert property (
      @(posedge clk) disable iff (!rst_n)
      (is_neg == gain_code[3])
  );

  // Expected HOLD: arithmetic right shift preserves sign for negative values
  p_ashr_preserves_neg: assert property (
      @(posedge clk) disable iff (!rst_n)
      (gain_code < 0) |-> (half_code < 0)
  );

  // Expected FAIL: gain_code == -8 produces vout == -0.8 (< -0.7)
  p_wrong_lower_bound: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout >= -0.7)
  );
`endif
endmodule
