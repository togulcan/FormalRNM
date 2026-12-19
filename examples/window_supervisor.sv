// SPDX-License-Identifier: MIT
//
// Benchmark example: Mixed-Signal Window Voltage Supervisor with Sticky Fault Latch.
//
// Exercises dual analog comparators (UV + OV), `$rtoi` quantization, and a
// digital sticky fault latch with explicit software clear.
module window_supervisor #(
    parameter real V_UV = 1.10,
    parameter real V_OV = 1.30
) (
    input  logic       clk,
    input  logic       rst_n,
    input  real        vin,
    input  logic       clear_fault,
    output logic       uv_trip,
    output logic       ov_trip,
    output logic       fault_latched,
    output logic [3:0] vin_tenths
);
  always_comb begin
    uv_trip    = (vin < V_UV);
    ov_trip    = (vin > V_OV);
    vin_tenths = 4'($rtoi(vin * 10.0));
  end

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      fault_latched <= 1'b0;
    end else if (clear_fault) begin
      fault_latched <= 1'b0;
    end else if (uv_trip || ov_trip) begin
      fault_latched <= 1'b1;
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (vin >= 0.0 && vin <= 1.5);
  end

  // Expected PASS (UNSAT): UV and OV thresholds are disjoint (1.10 < 1.30)
  p_no_simultaneous_uv_ov: assert property (
      @(posedge clk) disable iff (!rst_n)
      !(uv_trip && ov_trip)
  );

  // Expected PASS (UNSAT): any trip without clear_fault sets the sticky latch next cycle
  p_fault_implies_latch_next: assert property (
      @(posedge clk) disable iff (!rst_n)
      ((uv_trip || ov_trip) && !clear_fault) |=> fault_latched
  );

  // Expected FAIL (SAT): sticky latch can remain high even after vin returns to nominal
  p_no_fault_in_nominal: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vin >= 1.15 && vin <= 1.25) |-> (!fault_latched)
  );
`endif
endmodule
