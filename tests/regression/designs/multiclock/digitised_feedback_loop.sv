// SPDX-License-Identifier: MIT
// A switching converter whose digital controller sees the plant through $rtoi. The checker is bound.
module sampler (input logic clk, rst_n, input real vout, il, output logic [15:0] vm, im);
  always_ff @(negedge clk or negedge rst_n)
    if (!rst_n) begin vm <= 0; im <= 0; end
    else begin vm <= $rtoi(vout * 100.0); im <= $rtoi(il * 1000.0); end
endmodule
module power_stage (input logic clk, rst_n, sw, output real vout, il);
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin vout <= 0.0; il <= 0.0; end
    else begin
      il   <= il + ((sw ? 12.0 : 0.0) - vout) * 1.0e-3;
      vout <= vout + (il - vout / 10.0) * 2.0e-3;
    end
endmodule
module loop_m (input logic clk, rst_n, start);
  real vout, il; logic [15:0] vm, im; logic sw, fault; logic [1:0] st; logic [2:0] n;
  power_stage p (.*); sampler s (.*);
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin st <= 0; n <= 0; fault <= 0; end
    else begin
      fault <= vm > 700 || im > 1000;
      case (st)
        2'd0: if (start) st <= 2'd1;
        2'd1: begin n <= n + 1; if (fault) st <= 2'd3; else if (n == 1) st <= 2'd2; end
        2'd2: if (fault) st <= 2'd3;
        2'd3: if (!start) st <= 2'd0;
      endcase
    end
  assign sw = st == 2 && vm < 500;
endmodule
module loop_chk (input logic clk, rst_n, sw, input logic [1:0] st, input real il, input logic [15:0] im);
  default clocking @(posedge clk); endclocking
  default disable iff (!rst_n);
  a_sw: assert property (sw |-> st == 2);
  c_ramp: cover property (im >= 24);
endmodule
bind loop_m loop_chk chk (.*);
