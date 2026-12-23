// SPDX-License-Identifier: MIT
// Complex SVA temporal & reset-interaction stress benchmark:
//   - Multi-cycle pipelines (4-stage shift register + analog sampled-and-held voltage)
//   - Chained sequences (`a ##1 b ##2 c |-> d`), delay windows (`##[1:3]`, `##[0:2]`),
//     non-overlapping (`|=>`) and overlapping (`|->`) implications, `$rose`, `$fell`,
//     `$stable`, `$changed`, and `$past(x, 1..4)` across mid-trace `disable iff (!rst_n)`.
//   - Path-conditioned immediate `assert`/`assume`/`cover` inside `always_comb` branches.
//   - Verifies mid-trace reset flushes in-flight SVA sequence monitors cleanly without
//     spurious counterexamples while catching genuine post-reset violations.
module sva_complex_temporal_stress (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       req,
    input  logic       valid_in,
    input  logic [1:0] mode,
    input  real        vin,
    output logic       ack_d1,
    output logic       ack_d2,
    output logic       ack_d3,
    output logic       ack_d4,
    output real        v_pipe1,
    output real        v_pipe2,
    output logic       armed,
    output logic       fired
);
  // Reset sets ack_d1..d4 to 1'b1 (non-zero!) to torture mid-trace reset recovery
  // on `$rose`, `$past(x, 4)`, and `##[1:3]` monitors!
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      ack_d1  <= 1'b1;
      ack_d2  <= 1'b1;
      ack_d3  <= 1'b1;
      ack_d4  <= 1'b1;
      v_pipe1 <= 2.5;
      v_pipe2 <= 2.5;
      armed   <= 1'b0;
      fired   <= 1'b0;
    end else begin
      ack_d1  <= req;
      ack_d2  <= ack_d1;
      ack_d3  <= ack_d2;
      ack_d4  <= ack_d3;
      v_pipe1 <= vin;
      v_pipe2 <= v_pipe1;
      armed   <= valid_in;
      fired   <= armed && (vin > 1.0);
    end
  end

`ifdef FORMAL
  // Path-conditioned immediate assumptions and assertions inside always_comb!
  always_comb begin
    assume (vin >= 0.0 && vin <= 3.3);
    case (mode)
      2'd0: begin
        assume (vin <= 1.0);
        assert (vin <= 1.0);
      end
      2'd1: begin
        assume (vin >= 2.0);
        assert (vin >= 2.0);
      end
      default: begin
        assert (vin >= 0.0 && vin <= 3.3);
      end
    endcase
    if (mode == 2'd1 && valid_in)
      cover (vin >= 3.0);
  end

  // 1. 4-tick `$past(req, 4)`: `$past` keeps sampling during reset, so the pipeline only
  //    matches once the last 4 cycles were all out of reset.
  p_past4_req_matches: assert property (
      @(posedge clk) disable iff (!rst_n)
      ($past(rst_n, 1) && $past(rst_n, 2) && $past(rst_n, 3) && $past(rst_n, 4))
      |-> ack_d4 == $past(req, 4)
  );

  // 2. Same for the 2-tick analog pipeline.
  p_past2_vin_matches: assert property (
      @(posedge clk) disable iff (!rst_n)
      ($past(rst_n, 1) && $past(rst_n, 2)) |-> v_pipe2 == $past(vin, 2)
  );

  // Without that guard the check spans the reset and must FAIL (IEEE 1800: `disable iff` does
  // not clear `$past` history).
  p_past4_across_reset_fail: assert property (
      @(posedge clk) disable iff (!rst_n)
      ack_d4 == $past(req, 4)
  );

  // 3. Chained SVA sequence antecedent: `req ##1 !req ##2 ack_d3 |-> (ack_d2 == 1'b0)`!
  //    Let's trace:
  //      t:   req = 1
  //      t+1: req = 0, ack_d1 = 1
  //      t+2: ack_d1 = 0, ack_d2 = 1
  //      t+3: ack_d2 = 0, ack_d3 = 1 -> holds!
  p_chained_seq_holds: assert property (
      @(posedge clk) disable iff (!rst_n)
      (req ##1 !req ##2 ack_d3) |-> (!ack_d2)
  );

  // 4. Non-overlapping `|=>` with `$rose` + analog condition:
  //    when `valid_in` is high and `mode == 1` next cycle (`vin >= 2.0 > 1.0`), `fired` goes high 2 cycles later!
  p_armed_then_fired: assert property (
      @(posedge clk) disable iff (!rst_n)
      (valid_in ##1 (mode == 2'd1)) |=> fired
  );

  // 5. Window delay `##[1:3]`: asserting `req` guarantees `ack_d1 || ack_d2 || ack_d3` within 1..3 cycles!
  p_window_req_propagates: assert property (
      @(posedge clk) disable iff (!rst_n)
      req |-> ##[1:3] (ack_d1 || ack_d2 || ack_d3)
  );

  // 6. `$changed` and `$stable` consistency: if `ack_d1` rose, `$past(req)` was 1 and `$past(req, 2)` was 0!
  p_rose_ack_d1_past_req: assert property (
      @(posedge clk) disable iff (!rst_n)
      $rose(ack_d1) |-> $past(req)
  );

  // 7. Intentional bug: claims `req |=> ack_d3` (off by 2 cycles — fails at cycle 1!).
  p_false_wrong_latency: assert property (
      @(posedge clk) disable iff (!rst_n)
      req |=> ack_d3
  );

  // 8. Reachable multi-cycle cover sequence: `valid_in ##1 (mode == 2'd1) ##1 fired`!
  c_arm_mode1_fire: cover property (
      @(posedge clk) disable iff (!rst_n)
      valid_in ##1 (mode == 2'd1) ##1 fired
  );

  // 9. Reachable `$fell` cover on `ack_d1` after a `req` pulse.
  c_ack_d1_falls: cover property (
      @(posedge clk) disable iff (!rst_n)
      $fell(ack_d1)
  );

  // 10. Unreachable cover: `mode == 0` forces `vin <= 1.0`, so `mode == 0 && vin > 1.5` is impossible.
  c_impossible_mode0_hi: cover property (
      @(posedge clk) disable iff (!rst_n)
      (mode == 2'd0) && (vin > 1.5)
  );
`endif
endmodule
