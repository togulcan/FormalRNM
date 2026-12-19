// SPDX-License-Identifier: MIT
// Mixed-signal soft-start sequencer ramping v_rail +0.25 V/cycle clamped at 1.5 V.
//   t=0: v_rail = 0.00, pgood = 0
//   t=1: v_rail = 0.25, pgood = 0
//   t=2: v_rail = 0.50, pgood = 0
//   t=3: v_rail = 0.75, pgood = 0
//   t=4: v_rail = 1.00, pgood = 0
//   t=5: v_rail = 1.25, pgood = 1  (first cycle pgood asserts!)
//   t>=6: v_rail = 1.50, pgood = 1
module softstart_sequencer (
    input  logic clk,
    input  logic rst_n,
    input  logic en,
    output real  v_rail,
    output logic pgood
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      v_rail <= 0.0;
    end else if (en) begin
      if (v_rail < 1.5)
        v_rail <= (v_rail + 0.25 > 1.5) ? 1.5 : (v_rail + 0.25);
    end else begin
      v_rail <= 0.0;
    end
  end

  assign pgood = (v_rail >= 1.2);

`ifdef FORMAL
  always_comb begin
    assume (en == 1'b1);
  end

  // First reachable at cycle 5 (needs depth >= 6).
  c_reaches_pgood: cover property (
      @(posedge clk) disable iff (!rst_n)
      pgood
  );

  // Uses $past() inside a cover property.
  c_ramp_slew_past: cover property (
      @(posedge clk) disable iff (!rst_n)
      (v_rail - $past(v_rail) == 0.25)
  );

  // Non-overlapped implication cover (`|=>`).
  c_en_to_pgood_next: cover property (
      @(posedge clk) disable iff (!rst_n)
      (v_rail >= 1.0) |=> pgood
  );

  // 1-inductive invariant: rail never overshoots 1.5 V.
  p_vrail_never_overshoots: assert property (
      @(posedge clk) disable iff (!rst_n)
      (v_rail >= 0.0 && v_rail <= 1.5)
  );

  // Delayed-trigger 1-inductive assertion: pgood does not trigger until cycle 5!
  // Must be VACUOUS at depth=5 and NON-VACUOUS + PROVEN at depth=8.
  p_pgood_only_when_high: assert property (
      @(posedge clk) disable iff (!rst_n)
      pgood |-> (v_rail <= 1.5)
  );
`endif
endmodule
