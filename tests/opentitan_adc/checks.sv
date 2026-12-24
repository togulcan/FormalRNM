// SPDX-License-Identifier: MIT
module adc_checks (
    input logic       clk_adc_i, rst_adc_ni, adc_pd_i, adc_d_val_o, adc_en, adc_busy,
    input logic [1:0] adc_chnsel_i,
    input logic [9:0] adc_d_o,
    input logic [7:0] cnv_cyc,
    input real        adc_a0_ai, adc_a1_ai
);
  default clocking @(posedge clk_adc_i); endclocking
  default disable iff (!rst_adc_ni);

  // Input range of the converter, and the protocol described in adc.sv.
  always_comb m_range0: assume (adc_a0_ai >= 0.0 && adc_a0_ai <= 2.3);
  always_comb m_range1: assume (adc_a1_ai >= 0.0 && adc_a1_ai <= 2.3);
  m_one_channel:     assume property ($onehot0(adc_chnsel_i));
  m_enabled_first:   assume property (!adc_en |-> adc_chnsel_i == 0);
  m_stable_channel:  assume property (adc_busy |-> $stable(adc_chnsel_i));
  m_off_in_powerdown: assume property (disable iff (1'b0) adc_pd_i |-> adc_chnsel_i == 0);

  a_cycle_count: assert property (cnv_cyc <= 19);
  a_valid_idle:  assert property (adc_d_val_o |-> !adc_busy);

  // The result is the sampled voltage rounded down, so it is less than 1 LSB (2.3 V / 1023) off.
  // The division is not in a parameter: SystemVerilog would compute it with doubles, and the
  // rounding error of 2e-21 V is enough for a counterexample.
  sequence new_result;
    !adc_d_val_o ##1 adc_d_val_o && $past(adc_chnsel_i) == 2'b01;
  endsequence
  a_not_above: assert property (new_result |-> adc_d_o * 2.3 / 1023.0 <= $past(adc_a0_ai));
  a_within_1_lsb: assert property (new_result |-> $past(adc_a0_ai) < (adc_d_o + 1) * 2.3 / 1023.0);
  // Must fail: the converter is not that accurate.
  a_within_half_lsb: assert property (new_result |-> $past(adc_a0_ai) < (adc_d_o + 0.5) * 2.3 / 1023.0);

  c_full_scale: cover property (adc_d_val_o && adc_d_o == 10'h3ff);
  c_channel1:   cover property (adc_d_val_o && adc_d_o == 10'd512 && adc_chnsel_i == 2'b10);
endmodule

bind adc adc_checks checks (.*);
