// SPDX-License-Identifier: MIT
// Reset corner-case stress benchmark:
//   - 3-level hierarchy with renamed async reset (`por_b -> n_rst -> clr_n`) and
//     renamed clock (`clk -> mid_clk -> leaf_clk`), plus reversed sensitivity list
//     `@(negedge clr_n or posedge leaf_clk)` and explicit comparison `clr_n == 1'b0`.
//   - Coexisting async active-high reset (`@(posedge clk or posedge arst) if (arst == 1'b1)`).
//   - Unpacked struct (`real` + `logic`) and unpacked array reset initialization.
//   - Synchronous-only false-friend signals (`first`, `burst`, `worst`) that MUST NOT
//     be inferred as resets.
//   - Synchronous reset (`sync_rst`) unconstrained by default, initialized only when
//     explicitly selected via `set_reset sync_rst -active_high`.
//   - Explicit `initial` block and variable declaration initializer (remain active even
//     under `set_reset -none` / `--no-reset`).
//   - Deliberately omitted register (`forgot_rst`) inside an async-reset block (caught at t=0).
//   - Multi-tick `$past(pulse, 3)` under `disable iff (!por_b)`: history survives mid-trace reset.

typedef struct {
  real        v;
  logic [3:0] code;
} rnm_rail_t;

module reset_leaf_stage (
    input  logic       leaf_clk,
    input  logic       clr_n,
    input  logic       en,
    output logic [3:0] leaf_cnt
);
  // Reversed event order + explicit `== 1'b0` comparison + non-standard reset name `clr_n`.
  always_ff @(negedge clr_n or posedge leaf_clk) begin
    if (clr_n == 1'b0) begin
      leaf_cnt <= 4'd0;
    end else if (en && leaf_cnt < 4'd5) begin
      leaf_cnt <= leaf_cnt + 4'd1;
    end
  end
endmodule

module reset_mid_stage (
    input  logic       mid_clk,
    input  logic       n_rst,
    input  logic       en,
    output logic [3:0] mid_cnt
);
  reset_leaf_stage u_leaf (
      .leaf_clk(mid_clk),
      .clr_n   (n_rst),
      .en      (en),
      .leaf_cnt(mid_cnt)
  );
endmodule

module reset_corner_cases_stress (
    input  logic       clk,
    input  logic       por_b,
    input  logic       arst,
    input  logic       sync_rst,
    input  logic       first,
    input  logic       burst,
    input  logic       worst,
    input  logic       en,
    input  logic       pulse,
    input  logic [3:0] d_in,
    output logic [3:0] hier_cnt,
    output logic [3:0] arst_cnt,
    output logic [3:0] sync_q,
    output logic [3:0] first_q,
    output logic [3:0] burst_q,
    output logic [3:0] worst_q,
    output logic [3:0] init_blk_q,
    output logic [3:0] var_init_q,
    output logic [3:0] forgot_rst,
    output real        rail_v,
    output logic [3:0] lane0,
    output logic [3:0] lane1
);
  // 1. 3-level hierarchical async active-low reset (`por_b -> n_rst -> clr_n`).
  reset_mid_stage u_mid (
      .mid_clk(clk),
      .n_rst  (por_b),
      .en     (en),
      .mid_cnt(hier_cnt)
  );

  // 2. Async active-high reset with `arst == 1'b1`.
  always_ff @(posedge clk or posedge arst) begin
    if (arst == 1'b1) begin
      arst_cnt <= 4'd2;
    end else if (arst_cnt < 4'd6) begin
      arst_cnt <= arst_cnt + 4'd1;
    end
  end

  // 3. Unpacked struct + unpacked array reset + deliberately omitted `forgot_rst`.
  rnm_rail_t rail;
  logic [3:0] lanes [0:1];
  logic p1, p2, p3;

  always_ff @(posedge clk or negedge por_b) begin
    if (!por_b) begin
      rail.v    <= 1.0;
      rail.code <= 4'd3;
      lanes[0]  <= 4'd1;
      lanes[1]  <= 4'd2;
      p1        <= 1'b1;
      p2        <= 1'b1;
      p3        <= 1'b1;
      // Intentionally omit `forgot_rst` to test missing-reset bug detection!
    end else begin
      if (en && rail.v < 2.0)
        rail.v <= rail.v + 0.25;
      rail.code  <= (rail.code < 4'd7) ? (rail.code + 4'd1) : 4'd7;
      lanes[0]   <= (lanes[0] < 4'd4) ? (lanes[0] + 4'd1) : 4'd4;
      lanes[1]   <= (lanes[1] < 4'd5) ? (lanes[1] + 4'd1) : 4'd5;
      p1         <= pulse;
      p2         <= p1;
      p3         <= p2;
      forgot_rst <= (forgot_rst < 4'd8) ? (forgot_rst + 4'd1) : 4'd8;
    end
  end

  assign rail_v = rail.v;
  assign lane0  = lanes[0];
  assign lane1  = lanes[1];

  // 4. Synchronous-only false-friend signals (MUST NOT be guessed as resets!).
  always_ff @(posedge clk) begin
    if (first) first_q <= 4'd5;
    else       first_q <= d_in;

    if (burst) burst_q <= 4'd6;
    else       burst_q <= d_in;

    if (worst) worst_q <= 4'd7;
    else       worst_q <= d_in;
  end

  // 5. Genuine synchronous reset (unconstrained by default; active with explicit `set_reset`).
  always_ff @(posedge clk) begin
    if (sync_rst) sync_q <= 4'd11;
    else          sync_q <= (sync_q == 4'd11) ? 4'd11 : d_in;
  end

  // 6. Explicit `initial` block and variable declaration initializer (active even under --no-reset).
  initial begin
    init_blk_q = 4'd4;
  end
  always_ff @(posedge clk) begin
    if (init_blk_q < 4'd9)
      init_blk_q <= init_blk_q + 4'd1;
  end

  logic [3:0] var_init_reg = 4'd6;
  always_ff @(posedge clk) begin
    if (var_init_reg < 4'd10)
      var_init_reg <= var_init_reg + 4'd1;
  end
  assign var_init_q = var_init_reg;

`ifdef FORMAL
  // Auto-inferred structural async resets hold unboundedly!
  p_hier_cnt_bound: assert property (@(posedge clk) disable iff (!por_b)
      hier_cnt <= 4'd5);

  p_arst_cnt_bound: assert property (@(posedge clk) disable iff (arst)
      arst_cnt >= 4'd2 && arst_cnt <= 4'd6);

  p_struct_rail_bound: assert property (@(posedge clk) disable iff (!por_b)
      rail_v >= 1.0 && rail_v <= 2.25);

  p_array_lanes_bound: assert property (@(posedge clk) disable iff (!por_b)
      lane0 <= 4'd4 && lane1 <= 4'd5);

  // `$past` history survives a mid-trace `!por_b` pulse, so the 3-stage pipeline matches only
  // when the last 3 cycles were out of reset; the unguarded form must FAIL.
  p_past3_mid_reset: assert property (@(posedge clk) disable iff (!por_b)
      ($past(por_b, 1) && $past(por_b, 2) && $past(por_b, 3)) |-> p3 == $past(pulse, 3));
  p_past3_across_reset_fail: assert property (@(posedge clk) disable iff (!por_b)
      p3 == $past(pulse, 3));

  // Explicit `initial` and var decl initializers hold even when async reset is disabled!
  p_initial_blk_bound: assert property (@(posedge clk)
      init_blk_q >= 4'd4 && init_blk_q <= 4'd9);

  p_var_init_bound: assert property (@(posedge clk)
      var_init_q >= 4'd6 && var_init_q <= 4'd10);

  // False-friend signals MUST start unconstrained -> all three fail at cycle 0!
  p_first_not_reset_fail: assert property (@(posedge clk) first_q == 4'd5);
  p_burst_not_reset_fail: assert property (@(posedge clk) burst_q == 4'd6);
  p_worst_not_reset_fail: assert property (@(posedge clk) worst_q == 4'd7);

  // Omitted register inside async-reset block starts unconstrained -> fails at cycle 0!
  p_forgot_rst_fail: assert property (@(posedge clk) disable iff (!por_b)
      forgot_rst <= 4'd8);

  // Synchronous reset register: fails at cycle 0 by default, PROVEN with `set_reset sync_rst -active_high`!
  p_sync_rst_eq_11: assert property (@(posedge clk) disable iff (sync_rst)
      sync_q == 4'd11);
`endif
endmodule
