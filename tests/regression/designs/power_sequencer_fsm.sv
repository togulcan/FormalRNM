// SPDX-License-Identifier: MIT
// Multi-rail digital power sequencer FSM gated by analog power-good comparators.
module power_sequencer_fsm (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       start,
    input  real        va,
    input  real        vb,
    output logic [1:0] state,
    output logic       rail_a_en,
    output logic       rail_b_en,
    output logic       sys_ready
);
  localparam logic [1:0] S_IDLE   = 2'd0;
  localparam logic [1:0] S_RAIL_A = 2'd1;
  localparam logic [1:0] S_RAIL_B = 2'd2;
  localparam logic [1:0] S_READY  = 2'd3;

  logic va_ok;
  logic vb_ok;
  assign va_ok = (va >= 1.0);
  assign vb_ok = (vb >= 1.8);

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      state <= S_IDLE;
    end else begin
      case (state)
        S_IDLE:   if (start) state <= S_RAIL_A;
        S_RAIL_A: if (va_ok) state <= S_RAIL_B;
        S_RAIL_B: if (vb_ok) state <= S_READY;
        S_READY:  if (!va_ok || !vb_ok) state <= S_IDLE;
        default:  state <= S_IDLE;
      endcase
    end
  end

  always_comb begin
    rail_a_en = (state != S_IDLE);
    rail_b_en = (state == S_RAIL_B || state == S_READY);
    sys_ready = (state == S_READY);
  end

`ifdef FORMAL
  always_comb begin
    assume (va >= 0.0 && va <= 1.5);
    assume (vb >= 0.0 && vb <= 2.5);
  end

  // Expected HOLD: rail_b is never enabled unless rail_a is already enabled
  p_power_order: assert property (
      @(posedge clk) disable iff (!rst_n)
      rail_b_en |-> rail_a_en
  );

  // Expected HOLD: sys_ready requires both rails enabled
  p_ready_requires_both: assert property (
      @(posedge clk) disable iff (!rst_n)
      sys_ready |-> (rail_a_en && rail_b_en)
  );

  // Expected HOLD: cannot jump directly from S_IDLE to S_READY in one cycle
  p_no_skip_to_ready: assert property (
      @(posedge clk) disable iff (!rst_n)
      (state == S_IDLE) |=> (state != S_READY)
  );

  // Expected FAIL (reachability witness at cycle 3): S_READY IS reachable
  p_ready_unreachable: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!sys_ready)
  );
`endif
endmodule
