// SPDX-License-Identifier: MIT
// Power-electronics H-bridge dead-time controller with analog overcurrent blanking.
module hbridge_deadtime #(
    parameter real I_LIMIT = 5.0
) (
    input  logic clk,
    input  logic rst_n,
    input  logic cmd_hi,
    input  real  i_sense,
    output logic ocp_trip,
    output logic hi_drv,
    output logic lo_drv
);
  logic       hi_q;
  logic       lo_q;
  logic [1:0] dt_cnt;

  assign ocp_trip = (i_sense > I_LIMIT);

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      hi_q   <= 1'b0;
      lo_q   <= 1'b0;
      dt_cnt <= 2'd0;
    end else if (ocp_trip) begin
      hi_q   <= 1'b0;
      lo_q   <= 1'b0;
      dt_cnt <= 2'd2;
    end else if (dt_cnt != 2'd0) begin
      hi_q   <= 1'b0;
      lo_q   <= 1'b0;
      dt_cnt <= dt_cnt - 2'd1;
    end else if (cmd_hi) begin
      if (lo_q) begin
        lo_q   <= 1'b0;
        dt_cnt <= 2'd1;
      end else begin
        hi_q <= 1'b1;
      end
    end else begin
      if (hi_q) begin
        hi_q   <= 1'b0;
        dt_cnt <= 2'd1;
      end else begin
        lo_q <= 1'b1;
      end
    end
  end

  // Immediate analog overcurrent blanking on final gate outputs
  assign hi_drv = hi_q && !ocp_trip;
  assign lo_drv = lo_q && !ocp_trip;

`ifdef FORMAL
  always_comb begin
    assume (i_sense >= 0.0 && i_sense <= 10.0);
  end

  // Expected HOLD: shoot-through (both high-side and low-side ON) is IMPOSSIBLE
  p_no_shoot_through: assert property (
      @(posedge clk) disable iff (!rst_n)
      !(hi_drv && lo_drv)
  );

  // Expected HOLD: analog overcurrent immediately blanks both gate drivers
  p_ocp_blanks_gates: assert property (
      @(posedge clk) disable iff (!rst_n)
      ocp_trip |-> (!hi_drv && !lo_drv)
  );

  // Expected HOLD: cannot switch directly from lo_drv to hi_drv in 1 cycle (dead-time enforced)
  p_deadtime_lo_to_hi: assert property (
      @(posedge clk) disable iff (!rst_n)
      lo_drv |=> (!hi_drv)
  );

  // Expected FAIL: zero-latency tracking fails because of dead-time and OCP blanking
  p_zero_latency_hi: assert property (
      @(posedge clk) disable iff (!rst_n)
      (cmd_hi && !ocp_trip) |=> hi_drv
  );
`endif
endmodule
