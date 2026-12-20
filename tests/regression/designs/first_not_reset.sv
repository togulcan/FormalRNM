// SPDX-License-Identifier: MIT
// Regression probe (from architecture review §3.1):
// A signal named `first` contains the substring "rst", yet is NOT a reset signal.
// FormalRNM must NEVER infer cycle-0 State::init by signal name — `q` must start
// unconstrained so `p_assumes_q_starts_at_5_fail` fails at cycle 0!

module first_not_reset (
    input  logic       clk,
    input  logic       first,
    input  logic [3:0] d,
    output logic [3:0] q
);
  always_ff @(posedge clk) begin
    if (first)
      q <= 4'd5;
    else
      q <= d;
  end

`ifdef FORMAL
  // After `first` is asserted on cycle t, `q` MUST equal 5 on cycle t+1.
  p_first_loads_5: assert property (@(posedge clk)
      first |=> (q == 4'd5));

  // If `first` were mistakenly treated as a reset, `q` would be pinned to 5 at cycle 0.
  // Because `q` starts unconstrained, this MUST fail at cycle 0!
  p_assumes_q_starts_at_5_fail: assert property (@(posedge clk)
      (q == 4'd5));

  c_first_then_custom: cover property (@(posedge clk)
      first ##1 (q == 4'd5 && !first && d == 4'd9) ##1 (q == 4'd9));
`endif
endmodule
