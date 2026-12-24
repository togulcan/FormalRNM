// SPDX-License-Identifier: MIT
module sar_adc_checks #(parameter int N = 8, parameter real VREF = 1.2) (
    input logic         clk, rst_n, done, sample,
    input logic [N-1:0] code,
    input real          vin, v_hold
);
  localparam real LSB = VREF / 2.0 ** N;
  default clocking @(posedge clk); endclocking
  default disable iff (!rst_n);

  always_comb m_vin: assume (vin >= 0.0 && vin < VREF);

  a_hold:       assert property (v_hold >= 0.0 && v_hold < VREF);
  // `sample` is high again if the next conversion has already started to track the input.
  a_not_above:  assert property (done && !sample |-> code * LSB <= v_hold);
  a_within_lsb: assert property (done && !sample |-> v_hold < (code + 1) * LSB);
  a_done_pulse: assert property (done |=> !done);
  c_mid_scale:  cover property (done && !sample && code == 8'h80);
endmodule

bind sar_adc_top sar_adc_checks #(.N(N), .VREF(VREF)) checks (.v_hold(analog_i.v_hold), .*);
