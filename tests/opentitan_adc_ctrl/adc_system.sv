// SPDX-License-Identifier: MIT
// OpenTitan's ADC controller connected to OpenTitan's ADC. The registers are inputs, so the checks
// hold for every configuration that the assumptions in checks.sv allow. Both clock inputs of the
// controller get the same clock.
module adc_system
  import adc_ctrl_reg_pkg::*;
#(
    // for the bound checker, see checks.sv
    parameter int MIN_POWERUP = 6,
    parameter bit USE_LEMMAS  = 1'b0,
    // one fixed configuration and constant voltages: reaches a wake-up quickly
    parameter bit DIRECTED    = 1'b0
) (
    input  logic                       clk, rst_ni,
    input  real                        a0_i, a1_i,
    input  adc_ctrl_reg2hw_t           regs_i,
    output adc_ctrl_pkg::fsm_state_e   state,
    output logic                       wkup, intr
);
  logic             rst_n;
  real              a0, a1;
  adc_ctrl_reg2hw_t regs;
  always_comb begin
    rst_n = rst_ni; a0 = a0_i; a1 = a1_i; regs = regs_i;
    if (DIRECTED) begin
      a0 = 1.1; a1 = 0.3;
      regs = '0;
      regs.adc_en_ctl.adc_enable.q  = 1'b1;
      regs.adc_pd_ctl.pwrup_time.q  = 4'(MIN_POWERUP);
      regs.adc_sample_ctl.q         = 16'd1;
      regs.adc_lp_sample_ctl.q      = 8'd1;
      regs.adc_chn0_filter_ctl[0]   = '{min_v: 10'd400, max_v: 10'd489, cond: 1'b0, en: 1'b1};
    end
  end

  ast_pkg::adc_ast_req_t                       req;
  ast_pkg::adc_ast_rsp_t                       rsp;
  adc_ctrl_hw2reg_intr_state_reg_t             intr_state;
  adc_ctrl_hw2reg_adc_chn_val_mreg_t [1:0]     chn_val;
  adc_ctrl_hw2reg_adc_intr_status_reg_t        intr_status;
  adc_ctrl_hw2reg_filter_status_reg_t          filter_status;

  adc_ctrl_core ctrl (
      .clk_aon_i(clk), .rst_aon_ni(rst_n), .clk_i(clk), .rst_ni(rst_n),
      .reg2hw_i(regs), .intr_state_o(intr_state), .adc_chn_val_o(chn_val),
      .adc_intr_status_o(intr_status), .aon_filter_status_o(filter_status),
      .wkup_req_o(wkup), .intr_o(intr), .adc_i(rsp), .adc_o(req), .aon_fsm_state_o(state));

  adc adc_i (
      .adc_a0_ai(a0), .adc_a1_ai(a1), .adc_chnsel_i(req.channel_sel), .adc_pd_i(req.pd),
      .clk_adc_i(clk), .rst_adc_ni(rst_n), .adc_d_o(rsp.data), .adc_d_val_o(rsp.data_valid));
  if (DIRECTED) begin : g_directed
    always_comb m_no_reset: assume (rst_ni);
  end
endmodule
