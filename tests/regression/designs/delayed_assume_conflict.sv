// SPDX-License-Identifier: MIT
// Integrator ramping +0.5 V/cycle from 0.0 V with an assumption cap at 1.25 V:
//   t=0: v_cap = 0.0 (OK)
//   t=1: v_cap = 0.5 (OK)
//   t=2: v_cap = 1.0 (OK)
//   t=3: v_cap = 1.5 > 1.25 (assumptions become UNSAT at exact cycle 3!)
module delayed_assume_conflict (
    input  logic clk,
    input  logic rst_n,
    output real  v_cap
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      v_cap <= 0.0;
    else
      v_cap <= v_cap + 0.5;
  end

`ifdef FORMAL
  always_comb begin
    assume (rst_n == 1'b1);
    assume (v_cap <= 1.25);
  end

  p_cap_under_2v: assert property (
      @(posedge clk) disable iff (!rst_n)
      (v_cap < 2.0)
  );
`endif
endmodule
