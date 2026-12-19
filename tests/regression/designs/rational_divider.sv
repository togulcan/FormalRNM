// SPDX-License-Identifier: MIT
// Exact rational linear real arithmetic regression (no IEEE-754 rounding drift).
module rational_divider (
    input  logic clk,
    input  logic rst_n,
    input  real  vdd,
    output real  v_low,
    output real  v_high,
    output real  v_sum
);
  always_comb begin
    v_low  = vdd * 0.25;
    v_high = vdd * 0.75;
    v_sum  = v_low + v_high;
  end

`ifdef FORMAL
  always_comb begin
    assume (vdd > 1.0 && vdd < 2.0);
  end

  // Expected HOLD: exact rational arithmetic preserves 0.25*vdd + 0.75*vdd == vdd
  p_exact_partition: assert property (
      @(posedge clk) disable iff (!rst_n)
      (v_sum == vdd)
  );

  // Expected HOLD: exact rational scaling satisfies 0.1*vdd + 0.2*vdd == 0.3*vdd
  p_decimal_identity: assert property (
      @(posedge clk) disable iff (!rst_n)
      ((vdd * 0.1 + vdd * 0.2) == (vdd * 0.3))
  );

  // Expected FAIL: dense mathematical reals find 1.0 < vdd < 1.0001
  p_false_gap_above_1v: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vdd >= 1.0001)
  );
`endif
endmodule
