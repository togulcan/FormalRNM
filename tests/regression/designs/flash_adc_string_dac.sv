// SPDX-License-Identifier: MIT
// A flash ADC followed by a DAC. The chain of comparisons shares wires at many levels.
module flash_adc (input real vin, r1, r2, r3, output logic [1:0] q);
  logic d1, d2, d3;
  always_comb begin
    d1 = 0; d2 = 0; d3 = 0;
    if (0.0 <= vin && vin < r1) d1 = 0;
    else if (r1 <= vin && vin < r2) d1 = 1;
    else if (r2 <= vin && vin < r3) d2 = 1;
    else if (r3 <= vin) d3 = 1;
  end
  assign q = {d2 | d3, d1 | d3};
endmodule
module adc_dac (input logic clk, input real x, vref);
  real vin, vout, r1, r2, r3; logic [1:0] q;
  assign vin = x <= 0.0 ? 0.0 : x >= 1.0 ? 1.0 : x;
  assign r1 = vref / 4.0; assign r2 = r1 * 2.0; assign r3 = r1 + r2;
  flash_adc a (.*);
  always_comb if (q[1] & q[0]) vout = r3; else if (q[1] & ~q[0]) vout = r2; else if (~q[1] & q[0]) vout = r1; else vout = 0.0;
`ifdef FORMAL
  always_comb m_ref: assume (vref == 1.0);
  a_err: assert property (@(posedge clk) vin - vout <= 0.25 && vout <= vin);
`endif
endmodule
