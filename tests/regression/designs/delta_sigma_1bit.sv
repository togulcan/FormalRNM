// SPDX-License-Identifier: MIT
// First-order 1-bit Delta-Sigma modulator (classic mixed-signal formal benchmark).
// For |vin| <= 0.8, |acc| <= 1.8 is an exact inductive invariant across all cycles.
module delta_sigma_1bit (
    input  logic clk,
    input  logic rst_n,
    input  real  vin,
    output logic dout,
    output real  acc
);
  assign dout = (acc >= 0.0);

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      acc <= 0.0;
    end else begin
      if (dout)
        acc <= acc + vin - 1.0;
      else
        acc <= acc + vin + 1.0;
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (vin >= -0.8 && vin <= 0.8);
  end

  // Expected HOLD for all cycles: integrator never saturates beyond +/- 1.8 V
  p_integrator_stable: assert property (
      @(posedge clk) disable iff (!rst_n)
      (acc >= -1.8 && acc <= 1.8)
  );

  // Expected FAIL: cycle 1 reaches acc = -1.8 when vin = -0.8 (violates +/- 1.5 V)
  p_overtight_bound: assert property (
      @(posedge clk) disable iff (!rst_n)
      (acc >= -1.5 && acc <= 1.5)
  );
`endif
endmodule
