// SPDX-License-Identifier: MIT
//
// The clock crossing of one register by itself, with two clocks that are unrelated.
module cdc_block #(
    parameter bit HW_WRITES = 0
) (
    input  logic       clk_bus, clk_adc, rst_n,
    input  logic       we, re, regwen, hw_update,
    input  logic [1:0] wdata, hw_data,
    output logic       busy,
    output logic [1:0] rdata
);
  logic       reg_we, reg_re, reg_regwen;
  logic [1:0] reg_wdata, q;
  always_ff @(posedge clk_adc or negedge rst_n) begin
    if (!rst_n) q <= '0;
    else if (reg_we) q <= reg_wdata;
    else if (hw_update && HW_WRITES) q <= hw_data;
  end

  // The register block accepts no access while the crossing is busy.
  logic idle;
  assign idle = !busy;

  prim_reg_cdc #(
      .DataWidth(2), .ResetVal(2'h0), .BitMask(2'h3), .DstWrReq(HW_WRITES)
  ) dut (
      .clk_src_i(clk_bus), .rst_src_ni(rst_n), .clk_dst_i(clk_adc), .rst_dst_ni(rst_n),
      .src_regwen_i(regwen), .src_we_i(we && idle), .src_re_i(re && idle), .src_wd_i(wdata),
      .src_busy_o(busy), .src_qs_o(rdata),
      .dst_update_i(hw_update && HW_WRITES && !reg_we), .dst_ds_i(hw_data), .dst_qs_i(q),
      .dst_we_o(reg_we), .dst_re_o(reg_re), .dst_regwen_o(reg_regwen), .dst_wd_o(reg_wdata));
endmodule
