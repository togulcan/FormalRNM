// SPDX-License-Identifier: MIT
// 8-segment piecewise-linear analog transfer curve exercising deep mux chains.
module piecewise_linear_dac (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [2:0] seg,
    input  real        frac,
    output real        vout
);
  always_comb begin
    if (seg == 3'd0)      vout = 0.00 + frac * 0.10;
    else if (seg == 3'd1) vout = 0.10 + frac * 0.10;
    else if (seg == 3'd2) vout = 0.20 + frac * 0.15;
    else if (seg == 3'd3) vout = 0.35 + frac * 0.15;
    else if (seg == 3'd4) vout = 0.50 + frac * 0.20;
    else if (seg == 3'd5) vout = 0.70 + frac * 0.20;
    else if (seg == 3'd6) vout = 0.90 + frac * 0.25;
    else                  vout = 1.15 + frac * 0.25;
  end

`ifdef FORMAL
  always_comb begin
    assume (frac >= 0.0 && frac <= 1.0);
  end

  // Expected HOLD: output is always bounded within [0.00 V, 1.40 V]
  p_global_range: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout >= 0.0 && vout <= 1.40)
  );

  // Expected HOLD: upper half of segments (seg >= 4) always outputs >= 0.50 V
  p_upper_half_ge_0v5: assert property (
      @(posedge clk) disable iff (!rst_n)
      (seg >= 3'd4) |-> (vout >= 0.50)
  );

  // Expected FAIL: nonlinear slope exceeds 1.25 V in segment 7 (reaches 1.40 V)
  p_false_linear_cap: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout <= 1.25)
  );
`endif
endmodule
