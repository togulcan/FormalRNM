// SPDX-License-Identifier: MIT
// Coupled dual stateful real integrators with an exact conservation invariant.
module coupled_integrator (
    input  logic clk,
    input  logic rst_n,
    input  real  delta,
    output real  v1,
    output real  v2
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      v1 <= 1.0;
      v2 <= 1.0;
    end else begin
      v1 <= v1 + delta;
      v2 <= v2 - delta;
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (delta >= -0.1 && delta <= 0.1);
  end

  // Expected HOLD for all cycles: v1 + v2 == 2.0 is an exact inductive invariant
  p_conserved_sum: assert property (
      @(posedge clk) disable iff (!rst_n)
      (v1 + v2 == 2.0)
  );

  // Expected HOLD at depth <= 6 (cycles 0..5: max |v1 - v2| = 5 * 0.2 = 1.0)
  // Expected FAIL at depth >= 7 (cycle 6: reaches 1.2 > 1.0)
  p_diff_bounded_1v: assert property (
      @(posedge clk) disable iff (!rst_n)
      (v1 - v2 <= 1.0)
  );
`endif
endmodule
