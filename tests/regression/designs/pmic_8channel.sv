// SPDX-License-Identifier: MIT
// 8-channel mixed-signal PMIC exercising Cone-of-Influence (COI) pruning across
// independent analog channels and digital fault counters.
module pmic_channel #(
    parameter real V_MIN = 0.90,
    parameter real V_MAX = 1.30
) (
    input  logic       clk,
    input  logic       rst_n,
    input  real        vin,
    output logic       uv,
    output logic       ov,
    output logic [3:0] fault_cnt
);
  assign uv = (vin < V_MIN);
  assign ov = (vin > V_MAX);

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      fault_cnt <= 4'd0;
    else if (uv || ov) begin
      if (fault_cnt < 4'd15)
        fault_cnt <= fault_cnt + 4'd1;
    end else
      fault_cnt <= 4'd0;
  end
endmodule

module pmic_8channel (
    input  logic       clk,
    input  logic       rst_n,
    input  real        v0,
    input  real        v1,
    input  real        v2,
    input  real        v3,
    input  real        v4,
    input  real        v5,
    input  real        v6,
    input  real        v7,
    output logic [7:0] uv_bus,
    output logic [7:0] ov_bus,
    output logic [3:0] cnt0,
    output logic [3:0] cnt7
);
  logic [3:0] cnt1, cnt2, cnt3, cnt4, cnt5, cnt6;

  pmic_channel u_ch0 (.clk(clk), .rst_n(rst_n), .vin(v0), .uv(uv_bus[0]), .ov(ov_bus[0]), .fault_cnt(cnt0));
  pmic_channel u_ch1 (.clk(clk), .rst_n(rst_n), .vin(v1), .uv(uv_bus[1]), .ov(ov_bus[1]), .fault_cnt(cnt1));
  pmic_channel u_ch2 (.clk(clk), .rst_n(rst_n), .vin(v2), .uv(uv_bus[2]), .ov(ov_bus[2]), .fault_cnt(cnt2));
  pmic_channel u_ch3 (.clk(clk), .rst_n(rst_n), .vin(v3), .uv(uv_bus[3]), .ov(ov_bus[3]), .fault_cnt(cnt3));
  pmic_channel u_ch4 (.clk(clk), .rst_n(rst_n), .vin(v4), .uv(uv_bus[4]), .ov(ov_bus[4]), .fault_cnt(cnt4));
  pmic_channel u_ch5 (.clk(clk), .rst_n(rst_n), .vin(v5), .uv(uv_bus[5]), .ov(ov_bus[5]), .fault_cnt(cnt5));
  pmic_channel u_ch6 (.clk(clk), .rst_n(rst_n), .vin(v6), .uv(uv_bus[6]), .ov(ov_bus[6]), .fault_cnt(cnt6));
  pmic_channel u_ch7 (.clk(clk), .rst_n(rst_n), .vin(v7), .uv(uv_bus[7]), .ov(ov_bus[7]), .fault_cnt(cnt7));

`ifdef FORMAL
  always_comb begin
    assume (v0 >= 0.0 && v0 <= 2.0);
    assume (v7 >= 0.0 && v7 <= 2.0);
  end

  // Channel 0 only (channels 1..7 pruned by COI!): UV and OV are mutually exclusive
  p_ch0_disjoint: assert property (
      @(posedge clk) disable iff (!rst_n)
      !(uv_bus[0] && ov_bus[0])
  );

  // Channel 0 saturating counter stays <= 15 (PROVEN unboundedly!)
  p_ch0_cnt_bounded: assert property (
      @(posedge clk) disable iff (!rst_n)
      (cnt0 <= 4'd15)
  );

  // Channel 7 only (channels 0..6 pruned by COI!): cnt7 can reach 4 after 4 faulty cycles
  p_ch7_cnt_lt_4: assert property (
      @(posedge clk) disable iff (!rst_n)
      (cnt7 < 4'd4)
  );
`endif
endmodule
