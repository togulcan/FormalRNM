// SPDX-License-Identifier: MIT
// SV-RNM Regression Design 42: 4-channel analog sensor averager & clamp filter
// using user-defined combinational functions (early return & implicit return var)
// and static bounded `for` / `repeat` loops.

module functions_and_for_loops (
    input  logic clk,
    input  logic rst_n,
    input  real  ch [0:3],
    input  real  vref,
    output real  avg_clamped,
    output real  max_err,
    output logic [3:0] valid_mask,
    output logic [2:0] rep_tag
);
  function automatic real abs_real(input real a);
    if (a < 0.0)
      return -a;
    return a;
  endfunction

  function automatic real clamp_real(input real v, input real lo, input real hi);
    if (v < lo)
      clamp_real = lo;
    else if (v > hi)
      clamp_real = hi;
    else
      clamp_real = v;
  endfunction

  real acc;
  real c;
  real err;
  real clamped_now;

  always_comb begin
    acc = 0.0;
    max_err = 0.0;
    for (int i = 0; i < 4; i++) begin
      c = clamp_real(ch[i], 0.0, 2.5);
      acc += c;
      err = abs_real(c - vref);
      if (err > max_err)
        max_err = err;
      valid_mask[i] = (ch[i] >= 0.5) && (ch[i] <= 2.0);
    end
    clamped_now = acc * 0.25;

    rep_tag = 3'd0;
    repeat (4) begin
      rep_tag++;
    end
  end

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      avg_clamped <= 1.25;
    else
      avg_clamped <= clamped_now;
  end

`ifdef FORMAL
  always_comb begin
    a_vref: assume (vref >= 0.0 && vref <= 2.5);
  end

  // Clamped average is unconditionally within [0.0, 2.5] (1-inductive!).
  p_avg_in_range: assert property (@(posedge clk)
      avg_clamped >= 0.0 && avg_clamped <= 2.5);

  // Absolute error between two values in [0.0, 2.5] never exceeds 2.5.
  p_max_err_bound: assert property (@(posedge clk)
      max_err >= 0.0 && max_err <= 2.5);

  // repeat(4) increments rep_tag to exactly 4.
  p_rep_tag_is_4: assert property (@(posedge clk)
      rep_tag == 3'd4);

  // Tighter bound fails because channels can all be 2.5 V.
  p_avg_below_2_fail: assert property (@(posedge clk)
      avg_clamped <= 2.0);

  c_all_valid: cover property (@(posedge clk) valid_mask == 4'b1111);
`endif
endmodule
