// SPDX-License-Identifier: MIT
//
// Benchmark example: Hierarchical Multi-Rail PMIC Supervisor.
//
// Exercises module hierarchy flattening, multiple parameterized instances of
// an analog comparator submodule, and cross-module `real` / `logic` connections.
module analog_uv_cmp #(
    parameter real V_TH = 1.0
) (
    input  real  vin,
    output logic low_flag
);
  assign low_flag = (vin < V_TH);
endmodule

module fault_aggregator (
    input  logic clk,
    input  logic rst_n,
    input  logic f0,
    input  logic f1,
    output logic alert
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      alert <= 1'b0;
    else
      alert <= f0 || f1;
  end
endmodule

module hierarchical_pmic (
    input  logic clk,
    input  logic rst_n,
    input  real  vcore,
    input  real  vio,
    output logic vcore_low,
    output logic vio_low,
    output logic alert
);
  analog_uv_cmp #(.V_TH(0.85)) u_vcore_cmp (
      .vin      (vcore),
      .low_flag (vcore_low)
  );

  analog_uv_cmp #(.V_TH(1.65)) u_vio_cmp (
      .vin      (vio),
      .low_flag (vio_low)
  );

  fault_aggregator u_agg (
      .clk   (clk),
      .rst_n (rst_n),
      .f0    (vcore_low),
      .f1    (vio_low),
      .alert (alert)
  );

`ifdef FORMAL
  always_comb begin
    assume (vcore >= 0.0 && vcore <= 1.2);
    assume (vio >= 0.0 && vio <= 2.0);
  end

  // Expected PASS (UNSAT): if both rails are healthy, alert deasserts on next cycle
  p_both_ok_clears_alert: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!vcore_low && !vio_low) |=> (!alert)
  );

  // Expected FAIL (SAT): u_vcore_cmp trips below 0.85 V, so 0.82 V still sets vcore_low
  p_vcore_never_trips_above_0v8: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vcore >= 0.80) |-> (!vcore_low)
  );
`endif
endmodule
