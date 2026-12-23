// SPDX-License-Identifier: MIT
// Stress Regression: 64-bit signed/unsigned BV wraparound at 2^63-1 & 2^64-1,
// exact prime-denominator rational accumulation (1/3 + 1/7 + 1/11 = 131/231),
// `always_ff` non-blocking parallel swap (`a <= b; b <= a;`), and 16-channel
// COI pruning stress via `generate`.

module aux_analog_ch #(
    parameter real V_LIM = 1.5
) (
    input  logic       clk,
    input  logic       rst_n,
    input  real        vin,
    output real        v_filt,
    output logic [7:0] trip_cnt,
    output logic       alarm
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      v_filt   <= 0.0;
      trip_cnt <= 8'd0;
    end else begin
      v_filt <= 0.5 * v_filt + 0.5 * vin;
      if (v_filt > V_LIM && trip_cnt < 8'd255)
        trip_cnt <= trip_cnt + 8'd1;
    end
  end

  assign alarm = (trip_cnt >= 8'd2);
endmodule

module prover_stress_mixed_bounds (
    input  logic               clk,
    input  logic               rst_n,
    input  logic [63:0]        u64_in,
    input  logic signed [63:0] s64_in,
    input  real                aux_v [0:15],
    output logic [63:0]        u64_wrap,
    output logic signed [63:0] s64_wrap,
    output real                acc_rat,
    output logic [3:0]         step_cnt,
    output real                swap_a,
    output real                swap_b,
    output real                pre_swap_diff,
    output logic [15:0]        aux_alarm
);
  // 1. 64-bit unsigned & signed wraparound.
  always_comb begin
    u64_wrap = u64_in + 64'd1;
    s64_wrap = s64_in + 64'sd1;
  end

  // 2. Exact prime-denominator rational accumulation & parallel NBA swap.
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      acc_rat       <= 0.0;
      step_cnt      <= 4'd0;
      swap_a        <= 1.25;
      swap_b        <= 2.75;
      pre_swap_diff <= 1.5;
    end else begin
      if (step_cnt < 4'd6) begin
        acc_rat  <= acc_rat + (1.0 / 3.0) + (1.0 / 7.0) + (1.0 / 11.0);
        step_cnt <= step_cnt + 4'd1;
      end

      // Parallel NBA swap: RHS reads pre-clock values of swap_a and swap_b.
      swap_a        <= swap_b;
      swap_b        <= swap_a;
      pre_swap_diff <= swap_b - swap_a;
    end
  end

  // 3. 16 independent stateful analog+digital channels for COI pruning stress.
  real        aux_filt [0:15];
  logic [7:0] aux_cnt  [0:15];

  genvar c;
  generate
    for (c = 0; c < 16; c = c + 1) begin : gen_aux
      aux_analog_ch #(.V_LIM(1.5)) u_aux (
          .clk      (clk),
          .rst_n    (rst_n),
          .vin      (aux_v[c]),
          .v_filt   (aux_filt[c]),
          .trip_cnt (aux_cnt[c]),
          .alarm    (aux_alarm[c])
      );
    end
  endgenerate

`ifdef FORMAL
  always_comb begin
    a_aux15_range: assume (aux_v[15] >= 0.0 && aux_v[15] <= 3.3);
  end

  // 64-bit unsigned & signed wraparound boundaries (all 16 aux channels pruned by COI!).
  p_u64_max_wrap: assert property (@(posedge clk)
      (u64_in == 64'hFFFF_FFFF_FFFF_FFFF) |-> (u64_wrap == 64'd0));
  p_s64_max_wrap: assert property (@(posedge clk)
      (s64_in == 64'sh7FFF_FFFF_FFFF_FFFF) |-> (s64_wrap == 64'sh8000_0000_0000_0000));

  // Intentional FAIL: 64-bit signed increment wraps at INT64_MAX (64-bit signed CEX!).
  p_s64_inc_monotonic_fail: assert property (@(posedge clk)
      s64_wrap > s64_in);

  // Exact prime-denominator rational invariant: 1/3 + 1/7 + 1/11 = 131/231 (PROVEN unbounded!).
  p_exact_prime_rat_accum: assert property (@(posedge clk)
      (231.0 * acc_rat) == (131.0 * $itor(step_cnt)));

  // Parallel NBA swap invariants: exact 2-state orbit (1-inductive PROVEN!), sum==4.0,
  // period-2 restore, and non-inductive projection pre_swap_diff == +/-1.5.
  p_nba_swap_sum_inv: assert property (@(posedge clk)
      (swap_a + swap_b) == 4.0);
  p_nba_swap_orbit_inv: assert property (@(posedge clk)
      ((swap_a == 1.25 && swap_b == 2.75) || (swap_a == 2.75 && swap_b == 1.25)) &&
      ((pre_swap_diff == 1.5) || (pre_swap_diff == -1.5)));
  p_nba_swap_period2: assert property (@(posedge clk) disable iff (!rst_n)
      ($past(rst_n, 1) && $past(rst_n, 2)) |-> $past(swap_a, 2) == swap_a);
  p_nba_pre_diff_mag: assert property (@(posedge clk)
      (pre_swap_diff == 1.5) || (pre_swap_diff == -1.5));

  // Intentional FAIL: swap_a toggles to 2.75 after 1 clock cycle.
  p_nba_swap_stuck_fail: assert property (@(posedge clk) disable iff (!rst_n)
      swap_a == 1.25);

  // COI-isolated channel 15 check (prunes channels 0..14 + all 64-bit & rational logic!):
  // alarm requires >= 2 trips, so it cannot fire before cycle 3; fails by cycle 4.
  p_aux15_no_alarm_fail: assert property (@(posedge clk) disable iff (!rst_n)
      !aux_alarm[15]);

  // Cover exact 6-step rational target (6 * 131 / 231 = 786 / 231) and aux15 alarm.
  c_rat_step6: cover property (@(posedge clk) disable iff (!rst_n)
      step_cnt == 4'd6 && (231.0 * acc_rat) == 786.0);
  c_aux15_alarm: cover property (@(posedge clk) disable iff (!rst_n)
      aux_alarm[15]);
`endif
endmodule
