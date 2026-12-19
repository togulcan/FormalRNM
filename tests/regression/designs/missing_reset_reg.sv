// SPDX-License-Identifier: MIT
// Intentional RTL bug: `unreset_fault` is missing from the reset branch!
// Tests that the disprover treats unreset state as unconstrained (NOT 0).
module missing_reset_reg (
    input  logic clk,
    input  logic rst_n,
    output logic safe_reg,
    output logic unreset_fault
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      safe_reg <= 1'b0;
      // BUG: unreset_fault intentionally omitted from reset branch!
    end else begin
      safe_reg      <= safe_reg;
      unreset_fault <= unreset_fault;
    end
  end

`ifdef FORMAL
  // Expected HOLD: properly reset register stays 0 forever
  p_safe_stays_zero: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!safe_reg)
  );

  // Expected FAIL at cycle 0: unreset_fault can start at 1'b1!
  p_unreset_assumed_zero: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!unreset_fault)
  );
`endif
endmodule
