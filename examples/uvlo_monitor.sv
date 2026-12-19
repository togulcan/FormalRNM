// SPDX-License-Identifier: MIT
//
// Benchmark example: Under-Voltage Lockout (UVLO) Monitor.
//
// Analog front-end:
//   - Hysteretic comparator with +20 mV threshold offset around 2.50 V +/- 50 mV:
//       * Nominal thresholds:  V_TH_LOW = 2.45 V, V_TH_HIGH = 2.55 V
//       * Effective w/ offset: falling trip < 2.47 V, rising release > 2.57 V
//
// Digital back-end:
//   - 2-cycle deglitch shift register driving active-low system reset `uvlo_rst_n`.
//   - Resets into power-good state (comp_state = 0, deglitch_sr = 2'b00) at 3.3 V.
//
// Formal properties (enabled with -DFORMAL):
//   - Physical assumptions: 0.0 V <= vdd <= 3.6 V, slew rate |vdd - vdd_prev| <= 0.25 V/cycle.
//   - `p_reset_when_low` (expected PASS / UNSAT):
//       Two consecutive cycles of under-voltage detection assert active-low `uvlo_rst_n`.
//   - `p_hysteresis_holds` (expected PASS / UNSAT):
//       Once tripped, `comp_low` stays latched while vdd <= 2.55 V.
//   - `p_no_glitch_reset` (expected FAIL / SAT with multi-cycle counterexample):
//       Claims `uvlo_rst_n` never asserts when vdd >= 2.46 V — violated because the
//       +20 mV comparator offset shifts the effective falling trip point to 2.47 V,
//       allowing vdd = 2.465 V to slew down from 3.3 V, trip the comparator, and
//       propagate through the 2-cycle deglitcher.
module uvlo_monitor #(
    parameter real V_NOM    = 2.50,
    parameter real V_HYST   = 0.05,
    parameter real V_OFFSET = 0.02
) (
    input  logic clk,
    input  logic rst_n,
    input  real  vdd,
    output logic comp_low,
    output logic uvlo_rst_n
);
  localparam real V_TH_LOW  = V_NOM - V_HYST; // 2.45 V nominal
  localparam real V_TH_HIGH = V_NOM + V_HYST; // 2.55 V nominal

  // Effective thresholds shifted by +20 mV comparator offset (2.47 V / 2.57 V)
  real v_eff_low;
  real v_eff_high;
  always_comb begin
    v_eff_low  = V_TH_LOW + V_OFFSET;
    v_eff_high = V_TH_HIGH + V_OFFSET;
  end

  // Hysteretic comparator state (1 = under-voltage detected)
  logic comp_state;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      comp_state <= 1'b0;
    end else begin
      if (vdd < v_eff_low)
        comp_state <= 1'b1;
      else if (vdd > v_eff_high)
        comp_state <= 1'b0;
    end
  end

  assign comp_low = comp_state;

  // 2-cycle digital deglitcher driving active-low reset
  logic [1:0] deglitch_sr;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      deglitch_sr <= 2'b00;
    end else begin
      deglitch_sr <= {deglitch_sr[0], comp_state};
    end
  end

  assign uvlo_rst_n = !(deglitch_sr == 2'b11);

`ifdef FORMAL
  real vdd_prev;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      vdd_prev <= 3.3;
    else
      vdd_prev <= vdd;
  end

  // Physical rail bounds and slew-rate limit
  always_comb begin
    assume (vdd >= 0.0 && vdd <= 3.6);
    assume (vdd - vdd_prev <= 0.25);
    assume (vdd_prev - vdd <= 0.25);
  end

  // Expected PASS (UNSAT): 2 consecutive cycles of comp_state asserts uvlo_rst_n next cycle
  p_reset_when_low: assert property (
      @(posedge clk) disable iff (!rst_n)
      (deglitch_sr[0] && comp_state) |=> (!uvlo_rst_n)
  );

  // Expected PASS (UNSAT): once tripped, hysteresis + offset prevent release while vdd <= 2.55 V
  p_hysteresis_holds: assert property (
      @(posedge clk) disable iff (!rst_n)
      (comp_low && vdd <= V_TH_HIGH) |=> comp_low
  );

  // Expected FAIL (SAT): ignores +20 mV offset, falsely assumes vdd >= 2.46 V never resets
  p_no_glitch_reset: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vdd >= 2.46) |-> (uvlo_rst_n == 1'b1)
  );
`endif
endmodule
