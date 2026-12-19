// SPDX-License-Identifier: MIT
// Design with intentionally contradictory assumptions for sanity-check regressions.
module contradictory_assumes (
    input  logic clk,
    input  logic rst_n,
    input  real  vdd,
    output logic fault
);
  assign fault = (vdd < 1.0);

`ifdef FORMAL
  always_comb begin
    assume (vdd >= 2.5);
    assume (vdd <= 1.8);
  end

  // Trivially passes only because assumptions are UNSAT at cycle 0!
  p_bogus_claim: assert property (
      @(posedge clk) disable iff (!rst_n)
      1'b0
  );
`endif
endmodule
