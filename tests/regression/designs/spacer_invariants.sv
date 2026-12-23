// SPDX-License-Identifier: MIT
// Safe properties that need an auxiliary relation between registers. k-induction stays
// inconclusive at any depth (or diverges); the Spacer engine finds the invariant.
module spacer_invariants (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       en,
    input  logic       up,
    input  logic       dn,
    output logic [3:0] code,
    output real        vramp,
    output real        vp,
    output real        vn
);
  // The analog ramp follows the digital code: vramp == 0.1 * code.
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin
      code  <= 4'd0;
      vramp <= 0.0;
    end else if (en) begin
      if (code == 4'd10) begin
        code  <= 4'd0;
        vramp <= 0.0;
      end else begin
        code  <= code + 4'd1;
        vramp <= vramp + 0.1;
      end
    end

  // Differential pair: the common mode stays at zero.
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin
      vp <= 0.0;
      vn <= 0.0;
    end else if (up && !dn) begin
      vp <= vp + 0.25;
      vn <= vn - 0.25;
    end else if (dn && !up) begin
      vp <= vp - 0.25;
      vn <= vn + 0.25;
    end

`ifdef FORMAL
  p_ramp_limit : assert property (@(posedge clk) disable iff (!rst_n) vramp <= 1.0);
  p_common_mode : assert property (@(posedge clk) disable iff (!rst_n) (up && dn) |-> vp + vn == 0.0);
  // First violated at cycle 10.
  p_ramp_below_1v_fail : assert property (@(posedge clk) disable iff (!rst_n) vramp < 1.0);
  c_ramp_top : cover property (@(posedge clk) vramp == 1.0);
  c_ramp_above : cover property (@(posedge clk) vramp > 1.0);
`endif
endmodule
