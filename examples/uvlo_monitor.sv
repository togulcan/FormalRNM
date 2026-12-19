// SPDX-License-Identifier: MIT
//
// Benchmark example: Under-Voltage Lockout (UVLO) Monitor.
//
// Analog front-end:
//   - Comparator with +20 mV input offset and +/- 50 mV hysteresis around a
//     2.50 V nominal threshold:
//       * Falling trip (power-bad):  vdd + V_OFFSET < V_TH_LOW  (2.43 V effective)
//       * Rising release (power-ok): vdd + V_OFFSET > V_TH_HIGH (2.53 V effective)
//
// Digital back-end:
//   - 2-cycle deglitch shift register driving active-low system reset `uvlo_rst_n`.
//
// Formal properties (enabled with -DFORMAL):
//   - Physical assumptions: 0.0 V <= vdd <= 3.6 V, slew rate |vdd - vdd_prev| <= 0.25 V/cycle.
//   - `p_reset_when_low` (expected PASS / UNSAT):
//       If vdd stays below 2.40 V for 2 consecutive cycles, `uvlo_rst_n` asserts low.
//   - `p_no_glitch_reset` (expected FAIL / SAT with counterexample):
//       Claims `uvlo_rst_n` never asserts when vdd >= 2.42 V — violated because the
//       +20 mV comparator offset shifts the effective falling threshold to 2.43 V.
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
  localparam real V_TH_LOW  = V_NOM - V_HYST; // 2.45 V
  localparam real V_TH_HIGH = V_NOM + V_HYST; // 2.55 V

  // Effective sensed voltage including +20 mV comparator offset
  real v_sensed;
  always_comb begin
    v_sensed = vdd + V_OFFSET;
  end

  // Hysteretic comparator state (1 = under-voltage detected)
  logic comp_state;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      comp_state <= 1'b1;
    end else begin
      if (v_sensed < V_TH_LOW)
        comp_state <= 1'b1;
      else if (v_sensed > V_TH_HIGH)
        comp_state <= 1'b0;
    end
  end

  assign comp_low = comp_state;

  // 2-cycle digital deglitcher driving active-low reset
  logic [1:0] deglitch_sr;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      deglitch_sr <= 2'b11;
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

  // Expected PASS (UNSAT): sustained under-voltage asserts uvlo_rst_n
  p_reset_when_low: assert property (
      @(posedge clk) disable iff (!rst_n)
      (deglitch_sr == 2'b11) |-> (!uvlo_rst_n)
  );

  // Expected FAIL (SAT): ignores +20 mV offset, falsely assumes 2.42 V never trips
  p_no_glitch_reset: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vdd >= 2.42) |-> (uvlo_rst_n == 1'b1)
  );
`endif
endmodule
