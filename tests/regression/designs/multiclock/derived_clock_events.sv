// SPDX-License-Identifier: MIT
// Multi-clock mode (`--multiclock`): divided clock, second asynchronous clock, comparator edge,
// `$past` per property clock, and `disable iff` between clock edges.
// Properties ending in `_fail` are canaries that must be refuted.
module derived_clock_events (
    input  logic       clk,
    input  logic       clk2,
    input  logic       rst_n,
    input  logic [3:0] d,
    input  real        vin,
    output logic       div,
    output logic [3:0] q,
    output logic [3:0] q_div,
    output logic [3:0] q2,
    output logic [1:0] n_cross,
    output real        vheld
);
  logic comp;
  assign comp = (vin > 1.0);

  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin
      div <= 1'b0;
      q   <= 4'd0;
    end else begin
      div <= ~div;
      q   <= d;
    end

  // Runs one delta after `clk`, so it captures the `q` loaded by the same `clk` edge.
  always_ff @(posedge div or negedge rst_n)
    if (!rst_n) q_div <= 4'd0;
    else q_div <= q;

  always_ff @(posedge clk2 or negedge rst_n)
    if (!rst_n) q2 <= 4'd0;
    else q2 <= q;

  always @(posedge comp or negedge rst_n)
    if (!rst_n) begin
      n_cross <= 2'd0;
      vheld   <= 0.0;
    end else begin
      if (n_cross != 2'd3) n_cross <= n_cross + 2'd1;
      vheld <= vin;
    end

  always_comb begin
    // While `div` is high no newer posedge has happened, but `q` itself is stable too.
    p_same_slot_capture: assert (!rst_n || !div || q_div == q);
    p_held_level: assert (n_cross == 2'd0 || vheld > 1.0);
    p_reset_now: assert (rst_n || (q == 4'd0 && q_div == 4'd0 && q2 == 4'd0 && !div));
    p_q2_follows_q_fail: assert (!rst_n || q2 == q);
    c_three_crossings: cover (n_cross == 2'd3);
  end

  p_load: assert property (@(posedge clk) disable iff (!rst_n) 1'b1 |=> q == $past(d));
  p_div_toggles: assert property (@(posedge clk) disable iff (!rst_n) 1'b1 |=> div != $past(div));
  // At a div edge the preponed `div` is still low.
  p_sampled_before_edge: assert property (@(posedge div) !div);
  p_q2_past: assert property (@(posedge clk2) disable iff (!rst_n) 1'b1 |=> q2 == $past(q));
  // `d` may change between the clk and clk2 edges.
  p_cross_domain_fail: assert property (@(posedge clk2) disable iff (!rst_n) q == d);
  p_comp_low_before_cross: assert property (@(posedge comp) vin <= 1.0);
endmodule
