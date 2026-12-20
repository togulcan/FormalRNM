// SPDX-License-Identifier: MIT
// Stress Regression: Bounded recursive functions, constant-branch short-circuiting
// inside loops (`if (i > 0)`, `i > 0 && ch[i-1]`, ternary), 2D `foreach (mat[r, c])`,
// nested packed-struct-in-unpacked-struct-in-array with compound ops and bit-slices,
// and mixed implicit function-name return + early `return` inside `case` and `for`.

module sv_nested_aggregates_stress (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [1:0] mode,
    input  logic [2:0] init_code,
    input  real        v_in,
    input  real        ch [0:3],
    output int         fact5_out,
    output real        pow2_out,
    output real        diff_sum,
    output real        prev_sum,
    output logic [2:0] hi_prev_cnt,
    output real        mat_sum,
    output real        nested_v0,
    output logic [2:0] nested_code0,
    output logic       nested_ok0,
    output real        gain_out
);
  typedef struct packed {
    logic       ok;
    logic [2:0] code;
  } ch_status_t;

  typedef struct {
    ch_status_t st;
    real        v;
  } ch_entry_t;

  // Bounded recursive integer function (exercises constant-if short-circuiting).
  function automatic int fact(input int n);
    if (n <= 1)
      return 1;
    else
      return n * fact(n - 1);
  endfunction

  // Bounded recursive real function (exercises constant-ternary short-circuiting).
  function automatic real pow2_scale(input real v, input int n);
    return (n <= 0) ? v : pow2_scale(v + v, n - 1);
  endfunction

  // Mixed implicit return-variable assignment + conditional early `return` inside `case`/`for`.
  function automatic real classify_gain(input logic [1:0] m, input real x [0:3]);
    classify_gain = 0.0;
    case (m)
      2'd0: begin
        for (int i = 0; i < 4; i++) begin
          if (x[i] >= 2.0)
            return x[i] * 2.0;
          classify_gain += x[i];
        end
      end
      2'd1: return x[0] - x[1];
      2'd2: classify_gain = 1.5;
      default: classify_gain = -1.0;
    endcase
  endfunction

  real diff [0:3];
  real prev_or_zero [0:3];
  real mat [0:1][0:2];
  ch_entry_t entries [0:2];

  always_comb begin
    fact5_out = fact(5);
    pow2_out  = pow2_scale(v_in, 4);

    // Loop with guarded `ch[i - 1]` via `if`, ternary `?:`, and short-circuit `&&`.
    diff_sum    = 0.0;
    prev_sum    = 0.0;
    hi_prev_cnt = 3'd0;
    for (int i = 0; i < 4; i++) begin
      if (i > 0)
        diff[i] = ch[i] - ch[i - 1];
      else
        diff[i] = ch[0];
      prev_or_zero[i] = (i > 0) ? ch[i - 1] : 0.0;
      if (i > 0 && ch[i - 1] > 1.0)
        hi_prev_cnt += 3'd1;
      diff_sum += diff[i];
      prev_sum += prev_or_zero[i];
    end

    // 2D unpacked array populated and summed via 2D `foreach (mat[r, c])`.
    mat[0][0] = v_in;
    mat[0][1] = v_in * 2.0;
    mat[0][2] = v_in * 3.0;
    mat[1][0] = ch[0];
    mat[1][1] = ch[1];
    mat[1][2] = ch[2];
    mat_sum   = 0.0;
    foreach (mat[r, c])
      mat_sum += mat[r][c];

    // Nested packed-struct-in-unpacked-struct-in-array with compound ops & bit-slices.
    for (int i = 0; i < 3; i++) begin
      entries[i].v       = ch[i];
      entries[i].v      += 0.5;
      entries[i].v      -= 0.25;
      entries[i].st.code = init_code;
      entries[i].st.code |= 3'b001;
      entries[i].st.code &= 3'b101;
      entries[i].st.code[1] = 1'b1;
      entries[i].st.ok   = (entries[i].v >= 0.25);
    end
    nested_v0    = entries[0].v;
    nested_code0 = entries[0].st.code;
    nested_ok0   = entries[0].st.ok;

    gain_out = classify_gain(mode, ch);
  end

`ifdef FORMAL
  always_comb begin
    a_vin_bounds: assume (v_in >= -5.0 && v_in <= 5.0);
    a_ch0_bounds: assume (ch[0] >= 0.0 && ch[0] <= 4.0);
    a_ch1_bounds: assume (ch[1] >= 0.0 && ch[1] <= 4.0);
    a_ch2_bounds: assume (ch[2] >= 0.0 && ch[2] <= 4.0);
    a_ch3_bounds: assume (ch[3] >= 0.0 && ch[3] <= 4.0);
  end

  // 1. Bounded recursive functions exact identities.
  p_fact5_exact: assert property (@(posedge clk)
      fact5_out == 32'sd120);
  p_pow2_scale_exact: assert property (@(posedge clk)
      pow2_out == v_in * 16.0);

  // 2. Guarded `i > 0` telescoping sum & prefix sum & short-circuit `&&` count bound.
  p_telescoping_diff: assert property (@(posedge clk)
      diff_sum == ch[3]);
  p_prefix_sum_exact: assert property (@(posedge clk)
      prev_sum == (ch[0] + ch[1] + ch[2]));
  p_hi_prev_cnt_bound: assert property (@(posedge clk)
      hi_prev_cnt <= 3'd3);

  // 3. 2D foreach sum exact identity.
  p_mat_2d_sum: assert property (@(posedge clk)
      mat_sum == (v_in * 6.0 + ch[0] + ch[1] + ch[2]));

  // 4. Nested aggregate compound ops + bit-slice write exact checks.
  p_nested_compound_ops: assert property (@(posedge clk)
      nested_v0 == (ch[0] + 0.25) &&
      nested_code0[1:0] == 2'b11 &&
      nested_code0[2] == init_code[2] &&
      nested_ok0 == 1'b1);

  // 5. Mixed implicit return & early return inside case/for.
  p_fn_mode2_implicit: assert property (@(posedge clk)
      (mode == 2'd2) |-> (gain_out == 1.5));
  p_fn_mode3_default: assert property (@(posedge clk)
      (mode == 2'd3) |-> (gain_out == -1.0));
  p_fn_mode0_early_ret: assert property (@(posedge clk)
      (mode == 2'd0 && ch[0] >= 2.0) |-> (gain_out == ch[0] * 2.0));
  p_fn_mode0_fallthrough: assert property (@(posedge clk)
      (mode == 2'd0 && ch[0] < 2.0 && ch[1] < 2.0 && ch[2] < 2.0 && ch[3] < 2.0)
      |-> (gain_out == (ch[0] + ch[1] + ch[2] + ch[3])));

  // 6. Intentional failure: mode==0 with ch[0]==4.0 yields gain_out==8.0 > 6.0.
  p_gain_le_6_fail: assert property (@(posedge clk)
      (mode == 2'd0) |-> (gain_out <= 6.0));

  // 7. Cover hitting early return on iteration i==2 inside `case`+`for`.
  c_early_ret_iter2: cover property (@(posedge clk)
      mode == 2'd0 && ch[0] < 2.0 && ch[1] < 2.0 && ch[2] >= 2.0 && gain_out >= 5.0);
`endif
endmodule
