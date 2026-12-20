// SPDX-License-Identifier: MIT
// SV-RNM Regression Design 41: Power-good deglitcher verified with
// $rose, $fell, $stable, $changed, ##N, and ##[m:n] SVA properties.

module sva_edges_and_delays (
    input  logic clk,
    input  logic rst_n,
    input  real  vin,
    output logic raw_ok,
    output logic pgood
);
  logic d1, d2;

  always_comb begin
    raw_ok = (vin >= 1.8);
  end

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      d1    <= 1'b0;
      d2    <= 1'b0;
      pgood <= 1'b0;
    end else begin
      d1    <= raw_ok;
      d2    <= d1;
      pgood <= d1 & d2 & raw_ok;
    end
  end

`ifdef FORMAL
  always_comb begin
    a_rail: assume (vin >= 0.0 && vin <= 3.3);
  end

  // Wait for 1 cycle of valid reset before checking startup properties.
  always_ff @(posedge clk) begin
    a_no_early_drop: assume (rst_n);
  end

  // Fixed delay: when raw_ok stays high for 3 cycles (raw_ok && d1 && d2), pgood must assert on cycle +1.
  p_fixed_delay_pass: assert property (@(posedge clk) disable iff (!rst_n)
      (raw_ok && d1 && d2) |-> ##1 pgood);

  // Ranged delay: when raw_ok rises and stays stable high, pgood asserts in [1:3] cycles.
  // False in general because raw_ok may drop before pgood asserts (expected FAIL with CEX).
  p_window_without_hold_fail: assert property (@(posedge clk) disable iff (!rst_n)
      $rose(raw_ok) |-> ##[1:3] pgood);

  // Sampled-value $rose/$fell/$stable/$changed checks (accounting for 1-cycle FF latency).
  p_pgood_rise_needs_raw_ok: assert property (@(posedge clk) disable iff (!rst_n)
      $rose(pgood) |-> $past(raw_ok));

  p_pgood_fall_needs_raw_drop: assert property (@(posedge clk) disable iff (!rst_n)
      $fell(pgood) |-> (!$past(raw_ok) || !$past(d1) || !$past(d2)));

  p_stable_low_stays_low: assert property (@(posedge clk) disable iff (!rst_n)
      ($stable(raw_ok) && !raw_ok) |-> !pgood);

  // Wrong property: $changed(vin) does not force pgood to change.
  p_vin_change_forces_pgood_fail: assert property (@(posedge clk) disable iff (!rst_n)
      $changed(vin) |-> $changed(pgood));

  // Cover witnesses using multi-cycle sequences and edge functions.
  c_rise_to_pgood: cover property (@(posedge clk) disable iff (!rst_n)
      $rose(raw_ok) ##[1:3] pgood);

  c_pgood_fall: cover property (@(posedge clk) disable iff (!rst_n)
      pgood ##1 $fell(pgood));
`endif
endmodule
