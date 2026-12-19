// SPDX-License-Identifier: MIT
//
// Benchmark example: Discrete-Time First-Order Linear LDO Regulator.
//
// Exercises stateful `real` registers (`always_ff`), linear analog feedback
// dynamics, and load-dependent output droop:
//   vout[t+1] = vout[t] + GAIN * (VREF - vout[t]) - R_OUT * i_load[t]
module ldo_regulator #(
    parameter real VREF    = 1.80,
    parameter real GAIN    = 0.50,
    parameter real R_OUT   = 0.20,
    parameter real V_PG_TH = 1.65
) (
    input  logic clk,
    input  logic rst_n,
    input  logic en,
    input  real  i_load,
    output real  vout,
    output logic pgood
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      vout <= 0.0;
    end else if (en) begin
      vout <= vout + GAIN * (VREF - vout) - R_OUT * i_load;
    end else begin
      vout <= 0.0;
    end
  end

  assign pgood = (vout >= V_PG_TH);

`ifdef FORMAL
  // Physical load current bounds: 0 A to 0.5 A
  always_comb begin
    assume (i_load >= 0.0 && i_load <= 0.5);
  end

  // Expected PASS (UNSAT): first-order passive response never overshoots VREF
  p_vout_bounded_high: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout <= VREF)
  );

  // Expected PASS (UNSAT): disabling the regulator drops pgood on the next cycle
  p_disabled_no_pgood: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!en) |=> (!pgood)
  );

  // Expected FAIL (SAT): pgood is not immediately high upon enable / heavy load
  p_always_pgood_when_en: assert property (
      @(posedge clk) disable iff (!rst_n)
      en |-> pgood
  );
`endif
endmodule
