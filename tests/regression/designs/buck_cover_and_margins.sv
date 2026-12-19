// SPDX-License-Identifier: MIT
// Parameterized hierarchical power monitor testing cover sweeping and COI parity.
module buck_uv_cmp #(
    parameter real V_TH = 1.10
) (
    input  real  vin,
    output logic trip
);
  assign trip = (vin < V_TH);
endmodule

module buck_cover_and_margins #(
    parameter real V_TH = 1.10
) (
    input  logic       clk,
    input  logic       rst_n,
    input  real        v_buck,
    input  real        unused_rail,
    output logic       uv_trip,
    output logic [2:0] fault_cnt
);
  buck_uv_cmp #(.V_TH(V_TH)) u_cmp (
      .vin(v_buck),
      .trip(uv_trip)
  );

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      fault_cnt <= 3'd0;
    else if (uv_trip && fault_cnt < 3'd4)
      fault_cnt <= fault_cnt + 3'd1;
  end

`ifdef FORMAL
  always_comb begin
    assume (v_buck >= 1.0 && v_buck <= 1.5);
    assume (unused_rail >= 0.0 && unused_rail <= 5.0);
  end

  c_fault_reaches_3: cover property (
      @(posedge clk) disable iff (!rst_n)
      fault_cnt == 3'd3
  );

  p_fault_cnt_capped: assert property (
      @(posedge clk) disable iff (!rst_n)
      fault_cnt <= 3'd4
  );
`endif
endmodule
