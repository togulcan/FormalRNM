// SPDX-License-Identifier: MIT
// Discrete-time first-order RC low-pass filter:
//   y[t+1] = 0.75 * y[t] + 0.25 * x[t],  y[0] = 0.0,  x in [0.0, 1.0]
// Maximum reachable value at cycle k is 1 - 0.75^k:
//   k=0: 0.000, k=1: 0.250, k=2: 0.4375, k=3: 0.578125, k=4: 0.68359375
module rc_lowpass (
    input  logic clk,
    input  logic rst_n,
    input  real  x,
    output real  y
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      y <= 0.0;
    else
      y <= 0.75 * y + 0.25 * x;
  end

`ifdef FORMAL
  always_comb begin
    assume (x >= 0.0 && x <= 1.0);
  end

  // Expected HOLD: convex combination preserves [0.0, 1.0] for all cycles
  p_convex_bounds: assert property (
      @(posedge clk) disable iff (!rst_n)
      (y >= 0.0 && y <= 1.0)
  );

  // Expected HOLD at depth <= 4 (cycles 0..3: max is 0.578125 <= 0.60)
  // Expected FAIL at depth >= 5 (cycle 4: max is 0.68359375 > 0.60)
  p_below_0v60: assert property (
      @(posedge clk) disable iff (!rst_n)
      (y <= 0.60)
  );
`endif
endmodule
