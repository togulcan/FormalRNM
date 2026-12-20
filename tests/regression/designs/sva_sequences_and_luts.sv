// SPDX-License-Identifier: MIT
// SV-RNM Regression Design 45: Aggregate localparam LUTs/structs,
// early `return` inside `for` loops, descending `for`-loop bit reversal,
// standalone `a ##1 b` assertions, and multi-step sequence antecedents/consequents.

module sva_sequences_and_luts (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       trig,
    input  logic [3:0] in_bits,
    input  real        ch [0:3],
    output real        weighted_v,
    output real        nom_v,
    output int         first_over_2v,
    output real        prefix_sum,
    output logic [3:0] rev_bits,
    output logic       stage1,
    output logic       stage2,
    output logic       always_hi
);
  typedef struct {
    real V;
    real I;
  } ee_net_t;

  localparam real     COEFFS [0:3] = '{0.1, 0.2, 0.3, 0.4};
  localparam ee_net_t NOM_NET      = '{V: 1.8, I: 0.05};

  function automatic int find_first_over(input real a [0:3], input real thr);
    for (int i = 0; i < 4; i++) begin
      if (a[i] > thr)
        return i;
    end
    return -1;
  endfunction

  function automatic real sum_until_neg(input real a [0:3]);
    real acc;
    acc = 0.0;
    for (int i = 0; i < 4; i++)
      if (a[i] < 0.0)
        return acc;
      else
        acc = acc + a[i];
    return acc;
  endfunction

  ee_net_t nom_copy;
  assign nom_copy = NOM_NET;
  assign nom_v    = nom_copy.V;
  assign always_hi = 1'b1;

  always_comb begin
    weighted_v = 0.0;
    for (int i = 0; i < 4; i++)
      weighted_v += ch[i] * COEFFS[i];

    first_over_2v = find_first_over(ch, 2.0);
    prefix_sum    = sum_until_neg(ch);

    for (int j = 3; j >= 0; j--)
      rev_bits[j] = in_bits[3 - j];
  end

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      stage1 <= 1'b0;
      stage2 <= 1'b0;
    end else begin
      stage1 <= trig;
      stage2 <= stage1;
    end
  end

`ifdef FORMAL
  always_comb begin
    for (int k = 0; k < 4; k++)
      a_ch_bounds: assume (ch[k] >= -1.0 && ch[k] <= 3.0);
  end

  // Weighted average with convex weights {0.1, 0.2, 0.3, 0.4} stays in [-1.0, 3.0].
  p_weighted_bounds: assert property (@(posedge clk)
      weighted_v >= -1.0 && weighted_v <= 3.0);

  // Aggregate localparam struct copies exact nominal voltage.
  p_nom_v_exact: assert property (@(posedge clk)
      nom_v == 1.8);

  // Early return in for-loop: when ch[0] <= 2.0 && ch[1] > 2.0, result must be exactly 1.
  p_first_over_idx1: assert property (@(posedge clk)
      (ch[0] <= 2.0 && ch[1] > 2.0) |-> (first_over_2v == 1));

  // When ch[0] < 0.0, sum_until_neg returns immediately with 0.0 (not adding ch[1..3]).
  p_prefix_sum_early_stop: assert property (@(posedge clk)
      (ch[0] < 0.0) |-> (prefix_sum == 0.0));

  // When ch[0] >= 0.0 and ch[1] < 0.0, sum_until_neg returns exactly ch[0].
  p_prefix_sum_second_stop: assert property (@(posedge clk)
      (ch[0] >= 0.0 && ch[1] < 0.0) |-> (prefix_sum == ch[0]));

  // Descending for-loop bit reversal holds for all bits.
  p_bit_reverse: assert property (@(posedge clk)
      (rev_bits[3] == in_bits[0]) && (rev_bits[2] == in_bits[1]) &&
      (rev_bits[1] == in_bits[2]) && (rev_bits[0] == in_bits[3]));

  // Standalone sequence assertion (must NOT fail at cycle 0!).
  p_standalone_seq_pass: assert property (@(posedge clk)
      always_hi ##1 always_hi);

  // Multi-step fixed-delay consequent: trig -> stage1 next cycle -> stage2 cycle after.
  p_chain_consequent_pass: assert property (@(posedge clk) disable iff (!rst_n)
      trig |-> ##1 stage1 ##1 stage2);

  // Multi-step sequence antecedent: (trig ##1 stage1) implies stage2 on next cycle.
  p_seq_antecedent_pass: assert property (@(posedge clk) disable iff (!rst_n)
      (trig ##1 stage1) |=> stage2);

  // False property: first_over_2v is not guaranteed to be >= 0 (can be -1).
  p_first_over_nonneg_fail: assert property (@(posedge clk)
      first_over_2v >= 0);

  c_early_stop_hit: cover property (@(posedge clk)
      ch[0] >= 0.5 && ch[1] < 0.0 && prefix_sum >= 0.5);
`endif
endmodule
