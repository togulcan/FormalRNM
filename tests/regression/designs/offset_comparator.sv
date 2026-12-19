// SPDX-License-Identifier: MIT
// Parameterized comparator without hysteresis, designed to test -G V_OFFSET sweeps.
module offset_comparator #(
    parameter real V_TH     = 2.50,
    parameter real V_OFFSET = 0.02
) (
    input  logic clk,
    input  logic rst_n,
    input  real  vdd,
    output logic trip
);
  assign trip = (vdd < (V_TH + V_OFFSET));

`ifdef FORMAL
  always_comb begin
    assume (vdd >= 0.0 && vdd <= 3.6);
  end

  // HOLDS when V_OFFSET == 0.00 (effective threshold 2.50 < 2.51).
  // FAILS when V_OFFSET == 0.02 (effective threshold 2.52 > 2.51, CEX at vdd = 2.515).
  p_safe_above_2v51: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vdd >= 2.51) |-> (!trip)
  );

  // Always HOLDS for any V_OFFSET <= 0.05.
  p_safe_above_2v60: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vdd >= 2.60) |-> (!trip)
  );
`endif
endmodule
