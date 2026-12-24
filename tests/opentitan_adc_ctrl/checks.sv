// SPDX-License-Identifier: MIT
module adc_system_checks
  import adc_ctrl_reg_pkg::*;
  import adc_ctrl_pkg::*;
#(
    parameter int MIN_POWERUP = 6,    // smallest power-up time that software may set
    parameter bit USE_LEMMAS  = 1'b0  // assume the lemmas instead of checking them
) (
    input logic                  clk, rst_n,
    input real                   a0, a1,
    input adc_ctrl_reg2hw_t      regs,
    input fsm_state_e            state,
    input ast_pkg::adc_ast_req_t req,
    input ast_pkg::adc_ast_rsp_t rsp,
    input logic [3:0]            pwrup_cnt,
    input logic [15:0]           np_cnt,
    input logic [7:0]            match_pulse,
    input logic [9:0]            val0, val1
);
  default clocking @(posedge clk); endclocking
  default disable iff (!rst_n);

  // Voltages in the input range of the ADC. They may change in every cycle.
  always_comb m_range0: assume (a0 >= 0.0 && a0 <= 2.3);
  always_comb m_range1: assume (a1 >= 0.0 && a1 <= 2.3);

  // Software may enable, disable or reset the controller at any time, but sets the timing and the
  // filters only once.
  m_config: assume property (disable iff (1'b0) ##1
      $stable(regs.adc_pd_ctl) && $stable(regs.adc_sample_ctl) && $stable(regs.adc_lp_sample_ctl) &&
      $stable(regs.adc_chn0_filter_ctl) && $stable(regs.adc_chn1_filter_ctl));
  always_comb m_powerup: assume (regs.adc_pd_ctl.pwrup_time.q >= MIN_POWERUP);

  // The voltages that the ADC sampled for the two result registers.
  real a0_q, a1_q, v0, v1;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      a0_q <= 0.0; a1_q <= 0.0; v0 <= 0.0; v1 <= 0.0;
    end else begin
      a0_q <= a0; a1_q <= a1;
      if (regs.adc_fsm_rst.q) begin
        v0 <= 0.0; v1 <= 0.0;
      end else if (rsp.data_valid) begin
        if (req.channel_sel == 2'b01) v0 <= a0_q;
        if (req.channel_sel == 2'b10) v1 <= a1_q;
      end
    end
  end

  // Lemmas: proven first, then assumed in the proofs that need them.
  property p_powerup_count;
    !(state inside {PWRUP, LP_PWRUP}) |-> pwrup_cnt == 0;
  endproperty
  property p_sample_count;
    !(state inside {NP_0, NP_021, NP_1, NP_EVAL, NP_DONE}) |-> np_cnt == 0;
  endproperty
  // The result registers hold the sampled voltages, rounded down to a step of 2.3 V / 1023.
  property p_value0;
    val0 * 2.3 / 1023.0 <= v0 && v0 < (val0 + 1) * 2.3 / 1023.0;
  endproperty
  property p_value1;
    val1 * 2.3 / 1023.0 <= v1 && v1 < (val1 + 1) * 2.3 / 1023.0;
  endproperty

  if (USE_LEMMAS) begin : g_assume
    m_powerup_count: assume property (p_powerup_count);
    m_sample_count:  assume property (p_sample_count);
    m_value0:        assume property (p_value0);
    m_value1:        assume property (p_value1);
  end else begin : g_prove
    l_powerup_count: assert property (p_powerup_count);
    l_sample_count:  assert property (p_sample_count);
    l_value0:        assert property (p_value0);
    l_value1:        assert property (p_value1);

    // Must fail: the ADC rounds down, so the voltage can be above the upper limit of the window.
    a_too_strict: assert property (match_pulse[0] && regs.adc_chn0_filter_ctl[0].en.q &&
        !regs.adc_chn0_filter_ctl[0].cond.q |->
        v0 <= regs.adc_chn0_filter_ctl[0].max_v.q * 2.3 / 1023.0);
  end

  // From the pins to the wake-up: a filter fires only if the sampled voltages are inside (cond = 0)
  // or outside (cond = 1) of its window, up to one step of the ADC.
  for (genvar k = 0; k < 8; k++) begin : g_filter
    wire f0_en  = regs.adc_chn0_filter_ctl[k].en.q;
    wire f0_out = regs.adc_chn0_filter_ctl[k].cond.q;
    wire f1_en  = regs.adc_chn1_filter_ctl[k].en.q;
    wire f1_out = regs.adc_chn1_filter_ctl[k].cond.q;
    wire [9:0] min0 = regs.adc_chn0_filter_ctl[k].min_v.q;
    wire [9:0] max0 = regs.adc_chn0_filter_ctl[k].max_v.q;
    wire [9:0] min1 = regs.adc_chn1_filter_ctl[k].min_v.q;
    wire [9:0] max1 = regs.adc_chn1_filter_ctl[k].max_v.q;
    a_inside0:  assert property (match_pulse[k] && f0_en && !f0_out |->
        v0 >= min0 * 2.3 / 1023.0 && v0 < (max0 + 1) * 2.3 / 1023.0);
    a_inside1:  assert property (match_pulse[k] && f1_en && !f1_out |->
        v1 >= min1 * 2.3 / 1023.0 && v1 < (max1 + 1) * 2.3 / 1023.0);
    a_outside0: assert property (match_pulse[k] && f0_en && f0_out |->
        v0 < min0 * 2.3 / 1023.0 || v0 >= (max0 + 1) * 2.3 / 1023.0);
    a_outside1: assert property (match_pulse[k] && f1_en && f1_out |->
        v1 < min1 * 2.3 / 1023.0 || v1 >= (max1 + 1) * 2.3 / 1023.0);
  end
endmodule

bind adc_system adc_system_checks #(.MIN_POWERUP(MIN_POWERUP), .USE_LEMMAS(USE_LEMMAS)) checks (
    .pwrup_cnt(ctrl.u_adc_ctrl_fsm.pwrup_timer_cnt_q), .np_cnt(ctrl.u_adc_ctrl_fsm.np_sample_cnt_q),
    .match_pulse(ctrl.match_pulse), .val0(ctrl.chn0_val), .val1(ctrl.chn1_val), .*);
