// SPDX-License-Identifier: MIT
// Path-guarded immediate assumes and concurrent assume property regression.
module guarded_assumes (
    input  logic clk,
    input  logic rst_n,
    input  logic regulated_mode,
    input  real  vin,
    output logic over_volt
);
  assign over_volt = (vin > 2.0);

`ifdef FORMAL
  always_comb begin
    assume (vin >= 0.0 && vin <= 3.3);
    if (regulated_mode) begin
      assume (vin <= 1.8);
    end
  end

  // Expected HOLD: when regulated_mode is active, path-guarded assume bounds vin <= 1.8
  p_safe_in_regulated_mode: assert property (
      @(posedge clk) disable iff (!rst_n)
      regulated_mode |-> (!over_volt)
  );

  // Expected FAIL: when regulated_mode is 0, vin can reach 3.3 V and trigger over_volt
  p_safe_always: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!over_volt)
  );
`endif
endmodule
