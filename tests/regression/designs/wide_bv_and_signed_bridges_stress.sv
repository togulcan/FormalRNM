// SPDX-License-Identifier: MIT
// Arithmetic & width torture benchmark:
//   - Wide >64-bit bit-vectors (80-bit and 128-bit constants, concat, slice, shifts,
//     signed arithmetic right shift >>>, wraparound arithmetic).
//   - Signed vs unsigned $itor, $rtoi (truncation toward zero), implicit real->int
//     (round half away from zero per IEEE 1800 §6.12.2), negative half-integers
//     (-0.5, -1.5, +0.5, +1.5), and modulo 2^w wraparound on narrow signed/unsigned targets.
//   - Exercises IrSimplifier constant folding, width-noise elimination, Z3TsEncoder
//     64-bit chunked ConstBV encoding, base-10^9 pow2DecimalString, and Z3-free
//     arbitrary-precision BigInt/BigRat trace replay in verification_audit_tests.
module wide_bv_and_signed_bridges_stress (
    input  logic               clk,
    input  logic               rst_n,
    input  logic [79:0]        in80,
    input  logic signed [79:0] sin80,
    input  logic [3:0]         shamt,
    input  real                vin,
    output logic [127:0]       acc128,
    output logic [79:0]        shifted80,
    output logic signed [79:0] ashifted80,
    output logic signed [7:0]  r_trunc_s8,
    output logic signed [7:0]  r_round_s8,
    output logic [3:0]         r_wrap_u4,
    output real                rt_real
);
  // 128-bit constant spanning three 32-bit lanes across both 64-bit chunks:
  // [127:96] = 0, [95:64] = 1, [63:32] = 1, [31:0] = 1.
  localparam logic [127:0] K_STEP128 = 128'h0000_0000_0000_0001_0000_0001_0000_0001;
  localparam logic [79:0]  K_MASK80  = 80'hFFFF_0000_0000_0000_00FF;

  // Logical & arithmetic shifts on 80-bit vectors.
  assign shifted80  = (in80 & K_MASK80) >> shamt;
  assign ashifted80 = sin80 >>> shamt;

  // Real -> signed 8-bit truncation ($rtoi narrows 32-bit int -> 8-bit in IrSimplifier)
  // vs implicit round-half-away-from-zero.
  assign r_trunc_s8 = $rtoi(vin);
  assign r_round_s8 = vin;        // implicit real -> signed 8-bit: round half away from zero
  assign r_wrap_u4  = vin;        // implicit real -> unsigned 4-bit: round half away, mod 16
  assign rt_real    = $itor(r_trunc_s8);

  // Stateful 128-bit accumulator and narrow 4-bit counter (checking clean IR simplification).
  logic [3:0] small_cnt;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      acc128    <= 128'd0;
      small_cnt <= 4'd0;
    end else begin
      if (small_cnt < 4'd4) begin
        acc128    <= acc128 + K_STEP128;
        small_cnt <= small_cnt + 1; // 32-bit literal triggers slang zext<32> -> simplified away!
      end
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (vin >= -10.0 && vin <= 20.0);
    assume (shamt <= 4'd8);
  end

  // 1. 128-bit accumulator chunks stay identical across low/mid/high 32-bit lanes!
  p_acc128_lanes_equal: assert property (
      @(posedge clk) disable iff (!rst_n)
      (acc128[31:0] == acc128[63:32]) && (acc128[31:0] == acc128[95:64]) &&
      (acc128[127:96] == 32'd0) && (acc128[31:0] <= 32'd4)
  );

  // 2. 80-bit arithmetic right shift preserves sign bit of negative sin80!
  p_ashr80_preserves_neg_sign: assert property (
      @(posedge clk) disable iff (!rst_n)
      (sin80 < 80'sd0) |-> (ashifted80 < 80'sd0)
  );

  // 3. 80-bit masked right shift clears bits [63:8] whenever shamt == 0!
  p_lshr80_mask_zero_mid: assert property (
      @(posedge clk) disable iff (!rst_n)
      (shamt == 4'd0) |-> (shifted80[63:8] == 56'd0)
  );

  // 4. Negative half-integer exact rounding vs truncation:
  //    at vin == -2.5: $rtoi(-2.5) == -2, implicit round(-2.5) == -3!
  p_neg_half_trunc_vs_round: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin == -2.5) |-> (r_trunc_s8 == -8'sd2 && r_round_s8 == -8'sd3 && rt_real == -2.0)
  );

  // 5. Positive half-integer exact rounding vs truncation:
  //    at vin == +2.5: $rtoi(2.5) == +2, implicit round(2.5) == +3!
  p_pos_half_trunc_vs_round: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin == 2.5) |-> (r_trunc_s8 == 8'sd2 && r_round_s8 == 8'sd3)
  );

  // 6. Modulo-16 wraparound on unsigned 4-bit target: vin == 16.5 -> round 17 -> 17 mod 16 = 1!
  p_wrap_u4_16p5: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin == 16.5) |-> (r_wrap_u4 == 4'd1)
  );

  // 7. Negative wraparound on unsigned 4-bit target: vin == -1.5 -> round -2 -> -2 mod 16 = 14!
  p_wrap_u4_neg1p5: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin == -1.5) |-> (r_wrap_u4 == 4'd14)
  );

  // 8. Exact gap between $rtoi and implicit rounding is always in {-1, 0, +1}!
  p_trunc_round_diff_le_1: assert property (
      @(posedge clk) disable iff (!rst_n)
      ((r_round_s8 - r_trunc_s8) >= -8'sd1) && ((r_round_s8 - r_trunc_s8) <= 8'sd1)
  );

  // 9. False assertion: falsely assumes $rtoi(-2.5) == -3 (floor instead of trunc-toward-zero).
  p_false_rtoi_is_floor: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin < -2.0 && vin > -3.0) |-> (r_trunc_s8 == -8'sd3)
  );

  // 10. Cover: 128-bit accumulator reaches step 4 across all 3 chunks.
  c_acc128_reaches_4: cover property (
      @(posedge clk) disable iff (!rst_n)
      acc128 == 128'h0000_0000_0000_0004_0000_0004_0000_0004
  );
`endif
endmodule
