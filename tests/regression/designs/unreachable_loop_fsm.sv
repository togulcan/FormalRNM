// SPDX-License-Identifier: MIT
// Finite-state machine with an unreachable 2-state cycle leading to a bad state
// (proving simple-path k-Induction) and a mid-trace reset $rose check verifying that an
// asynchronous reset takes effect in the cycle it is sampled.
module unreachable_loop_fsm (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       flag,
    input  logic       pulse,
    output logic [2:0] state,
    output logic       saw_pulse
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      state     <= 3'd0;
      saw_pulse <= 1'b1; // resets to 1 so mid-trace reset creates a 0->1 transition on saw_pulse
    end else begin
      saw_pulse <= pulse;
      case (state)
        3'd0:    state <= 3'd1;
        3'd1:    state <= 3'd0;
        3'd4:    state <= 3'd5;
        3'd5:    state <= flag ? 3'd6 : 3'd4;
        default: state <= 3'd6;
      endcase
    end
  end

`ifdef FORMAL
  // Reachable states are strictly {0, 1}. Plain k-Induction loops in unreachable
  // cycle 4 <-> 5 -> 6 forever; simple-path k-Induction proves this unboundedly.
  p_never_bad_state: assert property (
      @(posedge clk) disable iff (!rst_n)
      state != 3'd6
  );

  // Mid-trace reset re-assertion test: async reset forces saw_pulse to 1 while pulse may be 0.
  // The 0->1 step happens in the (disabled) cycle where !rst_n is first sampled, so $rose is
  // never seen in the first cycle after release. A reset modelled one cycle late would fail.
  p_mid_reset_rose_safe: assert property (
      @(posedge clk) disable iff (!rst_n)
      $rose(saw_pulse) |-> $past(pulse)
  );

  // Reachable failure at cycle 1 (state transitions 0 -> 1).
  p_false_state_zero: assert property (
      @(posedge clk) disable iff (!rst_n)
      state == 3'd0
  );
`endif
endmodule
