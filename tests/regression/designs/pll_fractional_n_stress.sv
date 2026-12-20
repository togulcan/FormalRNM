// SPDX-License-Identifier: MIT
// Mixed-signal stress benchmark: Fractional-N PLL with 1st-order MASH sigma-delta
// fractional divider, PFD + charge-pump + 2nd-order discrete loop filter, linear
// VCO, and digital lock detector.
// Exercises tight BV <-> Real <-> BV closed-loop state coupling, exact rational
// fractional division, parameterizable loop gains, bounded control-voltage proofs,
// lock-acquisition cover witnesses, and tight overshoot failure detection.
module pll_fractional_n_stress #(
    parameter int  N_INT      = 8,
    parameter real F_REF      = 1.0,
    parameter real KVCO       = 0.5,
    parameter real F_FREE     = 8.0,
    parameter real KP         = 0.25,
    parameter real VCTRL_MIN  = 0.0,
    parameter real VCTRL_MAX  = 3.0,
    parameter real LOCK_ERR   = 0.25
) (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [2:0] frac_code,  // Fractional numerator k in [0..7] -> N_eff = N_INT + k/8
    input  real        disturb_v,  // Bounded supply/coupling disturbance on loop filter
    output logic [2:0] mash_acc,
    output logic       mash_carry,
    output real        vctrl,
    output real        f_vco,
    output real        freq_err,
    output logic [2:0] lock_cnt,
    output logic       locked
);
  // 1st-order MASH sigma-delta modulator accumulator:
  // sum = mash_acc + frac_code; carry = sum[3]; next_acc = sum[2:0].
  logic [3:0] mash_sum;
  assign mash_sum   = {1'b0, mash_acc} + {1'b0, frac_code};
  assign mash_carry = mash_sum[3];

  // Linear VCO and instantaneous divider feedback frequency.
  real div_n;
  assign div_n    = $itor(N_INT) + (mash_carry ? 1.0 : 0.0);
  assign f_vco    = F_FREE + KVCO * vctrl;
  // Target VCO frequency for instantaneous divider ratio is div_n * F_REF.
  assign freq_err = (div_n * F_REF) - f_vco;

  // Discrete charge-pump + proportional-integrating loop filter with rail clamp.
  real vctrl_raw;
  real vctrl_clamped;
  assign vctrl_raw = vctrl + KP * freq_err + disturb_v;
  assign vctrl_clamped = (vctrl_raw < VCTRL_MIN) ? VCTRL_MIN :
                         ((vctrl_raw > VCTRL_MAX) ? VCTRL_MAX : vctrl_raw);

  // Within lock window when |freq_err| <= LOCK_ERR.
  logic in_lock_win;
  assign in_lock_win = (freq_err >= -LOCK_ERR) && (freq_err <= LOCK_ERR);

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      mash_acc <= 3'd0;
      vctrl    <= 0.5;
      lock_cnt <= 3'd0;
      locked   <= 1'b0;
    end else begin
      mash_acc <= mash_sum[2:0];
      vctrl    <= vctrl_clamped;
      if (in_lock_win) begin
        if (lock_cnt < 3'd4)
          lock_cnt <= lock_cnt + 3'd1;
        if (lock_cnt >= 3'd3)
          locked <= 1'b1;
      end else begin
        lock_cnt <= 3'd0;
        locked   <= 1'b0;
      end
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (disturb_v >= -0.05 && disturb_v <= 0.05);
  end

  // 1. Control voltage ALWAYS stays strictly within [VCTRL_MIN, VCTRL_MAX] (PROVEN).
  p_vctrl_within_rails: assert property (
      @(posedge clk) disable iff (!rst_n)
      vctrl >= VCTRL_MIN && vctrl <= VCTRL_MAX
  );

  // 2. VCO frequency stays strictly within [F_FREE, F_FREE + KVCO * VCTRL_MAX] (PROVEN).
  p_fvco_bounded: assert property (
      @(posedge clk) disable iff (!rst_n)
      f_vco >= F_FREE && f_vco <= (F_FREE + KVCO * VCTRL_MAX)
  );

  // 3. Lock counter saturates cleanly at 4 and never overflows (PROVEN).
  p_lock_cnt_saturated: assert property (
      @(posedge clk) disable iff (!rst_n)
      lock_cnt <= 3'd4
  );

  // 4. `locked` can only be asserted when `lock_cnt == 3'd4` (PROVEN via k-induction).
  p_locked_implies_cnt4: assert property (
      @(posedge clk) disable iff (!rst_n)
      locked |-> (lock_cnt == 3'd4)
  );

  // 5. Intentional false spec: claims vctrl never exceeds 0.6 V (fails as MASH carry
  //    pushes div_n = 9 -> f_target = 9.0 -> vctrl rises past 0.6 V!).
  p_false_vctrl_tight_cap: assert property (
      @(posedge clk) disable iff (!rst_n)
      vctrl <= 0.6
  );

  // 6. Reachable cover: MASH carry fires and PLL still achieves full lock!
  c_mash_carry_fires: cover property (
      @(posedge clk) disable iff (!rst_n)
      mash_carry
  );
  c_pll_locks: cover property (
      @(posedge clk) disable iff (!rst_n)
      locked
  );

  // 7. Unreachable cover: lock_cnt never reaches 5.
  c_lock_cnt_5_unreach: cover property (
      @(posedge clk) disable iff (!rst_n)
      lock_cnt == 3'd5
  );
`endif
endmodule
