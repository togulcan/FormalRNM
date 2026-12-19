// SPDX-License-Identifier: MIT
// SV-RNM UVLO monitor with cover properties (reachable + unreachable + non-vacuous)
// and a dead-antecedent assertion for vacuity regression testing.
module uvlo_cover_vacuity #(
    parameter real V_TH_LOW  = 2.45,
    parameter real V_TH_HIGH = 2.55
) (
    input  logic       clk,
    input  logic       rst_n,
    input  real        vdd,
    output logic       uvlo_trip,
    output logic [1:0] deglitch_cnt
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      deglitch_cnt <= 2'd0;
      uvlo_trip    <= 1'b0;
    end else if (vdd < V_TH_LOW) begin
      if (deglitch_cnt < 2'd2)
        deglitch_cnt <= deglitch_cnt + 2'd1;
      if (deglitch_cnt == 2'd1)
        uvlo_trip <= 1'b1;
    end else if (vdd > V_TH_HIGH) begin
      deglitch_cnt <= 2'd0;
      uvlo_trip    <= 1'b0;
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (vdd >= 0.0 && vdd <= 3.6);
  end

  // Reachable cover: UVLO trips after 2 consecutive low cycles (cycle >= 2).
  c_uvlo_trips: cover property (
      @(posedge clk) disable iff (!rst_n)
      uvlo_trip
  );

  // Reachable implication cover: when tripped, supply is below high threshold or recovering.
  c_trip_low_vdd: cover property (
      @(posedge clk) disable iff (!rst_n)
      uvlo_trip |-> (vdd < V_TH_LOW)
  );

  // Unreachable cover: counter saturates at 2, never reaches 3.
  c_cnt_reaches_3: cover property (
      @(posedge clk) disable iff (!rst_n)
      deglitch_cnt == 2'd3
  );

  // Unreachable implication cover: antecedent (vdd > 4.0) violates input assume.
  c_impossible_overvolt: cover property (
      @(posedge clk) disable iff (!rst_n)
      (vdd > 4.0) |-> uvlo_trip
  );

  // Vacuous assertion: antecedent (vdd < 0.0) can never trigger under input assume.
  p_vacuous_negative_vdd: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vdd < 0.0) |-> uvlo_trip
  );

  // Non-vacuous assertion: trips only when counter hits 2 or stays latched.
  p_nonvacuous_trip: assert property (
      @(posedge clk) disable iff (!rst_n)
      uvlo_trip |-> (deglitch_cnt <= 2'd2)
  );
`endif
endmodule
