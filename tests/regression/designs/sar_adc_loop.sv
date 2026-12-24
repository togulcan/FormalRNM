// SPDX-License-Identifier: MIT
// Successive approximation with a DAC that weighs its bits by `2.0 ** (k - 4)`.
module sar_loop (input logic clk, rst_n, input real vin, output logic [3:0] code, output real vdac, output logic done);
  logic [2:0] i; real held;
  always_comb begin vdac = 0.0; for (int k = 0; k < 4; k++) if (code[k]) vdac = vdac + 2.0 ** (k - 4); end
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin code <= 4'b1000; i <= 3; held <= vin; done <= 0; end
    else if (!done) begin
      if (vdac > held) code[i[1:0]] <= 1'b0;
      if (i == 0) done <= 1; else begin i <= i - 1; code[i[1:0] - 2'd1] <= 1'b1; end
    end
`ifdef FORMAL
  always_comb m_vin: assume (vin >= 0.0 && vin < 1.0);
  a_lo: assert property (@(posedge clk) disable iff (!rst_n) done |-> vdac <= held);
  a_hi: assert property (@(posedge clk) disable iff (!rst_n) done |-> held < vdac + 0.0625);
`endif
endmodule
