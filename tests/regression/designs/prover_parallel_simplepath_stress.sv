// SPDX-License-Identifier: MIT
// Wave 2 prover stress design: 16 mixed properties combining a 4-state unreachable
// FSM cycle (requiring simple-path k-Induction), a coupled analog real low-pass
// integrator, multiple reachable/unreachable covers, vacuous checks, and a deep
// cycle-6 reachable bug — exercised across serial and parallel worker counts.
module prover_parallel_simplepath_stress (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       flag,
    input  real        vin,
    output logic [3:0] fsm,
    output logic [3:0] cnt,
    output real        vfilt
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      fsm   <= 4'd0;
      cnt   <= 4'd0;
      vfilt <= 0.0;
    end else begin
      cnt <= cnt + 4'd1;
      case (fsm)
        4'd0:    fsm <= 4'd1;
        4'd1:    fsm <= 4'd0;
        4'd4:    fsm <= 4'd5;
        4'd5:    fsm <= 4'd6;
        4'd6:    fsm <= 4'd7;
        4'd7:    fsm <= flag ? 4'd8 : 4'd4;
        default: fsm <= 4'd8;
      endcase
      vfilt <= 0.5 * vfilt + 0.5 * vin;
    end
  end

  // Mixed-domain BV -> Real bridge driven by FSM (requires both $itor and simple-path!).
  real vdac;
  assign vdac = (fsm == 4'd8) ? 10.0 : ($itor(fsm) * 0.5 + 0.25 * vin);

`ifdef FORMAL
  always_comb begin
    assume (vin >= 0.0 && vin <= 3.0);
  end

  // --- Simple-path k-Induction targets (need state-distinctness to close!) ---
  p_fsm_never_8: assert property (@(posedge clk) disable iff (!rst_n) fsm != 4'd8);
  p_vfilt_bounded: assert property (@(posedge clk) disable iff (!rst_n)
      vfilt >= 0.0 && vfilt <= 3.0);
  p_fsm_and_vfilt: assert property (@(posedge clk) disable iff (!rst_n)
      (fsm != 4'd8) && (vdac <= 4.5));
  p_vin_safe_hi: assert property (@(posedge clk) disable iff (!rst_n) vin <= 3.0);
  p_vin_safe_lo: assert property (@(posedge clk) disable iff (!rst_n) vin >= 0.0);
  p_vfilt_nonneg: assert property (@(posedge clk) disable iff (!rst_n) vfilt >= 0.0);

  // --- Reachable failures at staggered depths (cycles 2, 4, 6) ---
  p_fail_at_2: assert property (@(posedge clk) disable iff (!rst_n) cnt < 4'd2);
  p_fail_at_4: assert property (@(posedge clk) disable iff (!rst_n) cnt < 4'd4);
  p_fail_at_6: assert property (@(posedge clk) disable iff (!rst_n) cnt < 4'd6);

  // --- Reachable covers ---
  c_fsm_1: cover property (@(posedge clk) disable iff (!rst_n) fsm == 4'd1);
  c_cnt_3: cover property (@(posedge clk) disable iff (!rst_n) cnt == 4'd3);
  c_cnt_5: cover property (@(posedge clk) disable iff (!rst_n) cnt == 4'd5);
  c_vfilt_high: cover property (@(posedge clk) disable iff (!rst_n) vfilt >= 2.5);

  // --- Unreachable covers ---
  c_unreach_fsm8: cover property (@(posedge clk) disable iff (!rst_n) fsm == 4'd8);
  c_unreach_vfilt: cover property (@(posedge clk) disable iff (!rst_n) vfilt > 4.0);

  // --- Vacuous assertion (dead antecedent under assume) ---
  p_vacuous_dead: assert property (@(posedge clk) disable iff (!rst_n)
      (vin < -0.5) |-> (vfilt > 5.0));
`endif
endmodule
