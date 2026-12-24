// SPDX-License-Identifier: MIT
//
// OpenTitan's complete ADC controller, connected to OpenTitan's ADC. Software talks to it over the
// bus. Both clocks of the controller are the same clock here.
module adc_ctrl_system #(
    parameter int MIN_POWERUP = 6 // for the bound checker, see checks.sv
) (
    input  logic                             clk, rst_n,
    input  real                              a0, a1,
    input  tlul_pkg::tl_h2d_t                tl_i,
    output tlul_pkg::tl_d2h_t                tl_o,
    input  prim_alert_pkg::alert_rx_t [0:0]  alert_rx,
    output prim_alert_pkg::alert_tx_t [0:0]  alert_tx,
    output logic                             wkup, intr
);
  ast_pkg::adc_ast_req_t req;
  ast_pkg::adc_ast_rsp_t rsp;

  adc_ctrl dut (
      .clk_i(clk), .clk_aon_i(clk), .rst_ni(rst_n), .rst_aon_ni(rst_n), .tl_i, .tl_o,
      .alert_rx_i(alert_rx), .alert_tx_o(alert_tx), .adc_o(req), .adc_i(rsp),
      .intr_match_pending_o(intr), .wkup_req_o(wkup));

  adc adc_i (
      .adc_a0_ai(a0), .adc_a1_ai(a1), .adc_chnsel_i(req.channel_sel), .adc_pd_i(req.pd),
      .clk_adc_i(clk), .rst_adc_ni(rst_n), .adc_d_o(rsp.data), .adc_d_val_o(rsp.data_valid));
endmodule
