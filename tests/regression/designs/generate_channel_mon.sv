// SPDX-License-Identifier: MIT
// Multi-channel analog fault monitor using generate-if and generate-for blocks.
module generate_channel_mon #(
    parameter bit  ACTIVE_HIGH = 1,
    parameter real V_MIN       = 0.90
) (
    input  logic       clk,
    input  logic       rst_n,
    input  real        v0,
    input  real        v1,
    input  real        v2,
    output logic [2:0] ch_fault,
    output logic       any_fault
);
  logic [2:0] raw_low;
  assign raw_low[0] = (v0 < V_MIN);
  assign raw_low[1] = (v1 < V_MIN);
  assign raw_low[2] = (v2 < V_MIN);

  genvar i;
  generate
    for (i = 0; i < 3; i = i + 1) begin : g_ch
      if (ACTIVE_HIGH) begin : g_pol
        assign ch_fault[i] = raw_low[i];
      end else begin : g_pol
        assign ch_fault[i] = !raw_low[i];
      end
    end
  endgenerate

  assign any_fault = |ch_fault;

`ifdef FORMAL
  always_comb begin
    assume (v0 >= 0.0 && v0 <= 1.8);
    assume (v1 >= 0.0 && v1 <= 1.8);
    assume (v2 >= 0.0 && v2 <= 1.8);
  end

  // Expected HOLD: any_fault matches reduction OR of ch_fault
  p_or_reduction: assert property (
      @(posedge clk) disable iff (!rst_n)
      any_fault == (ch_fault[0] || ch_fault[1] || ch_fault[2])
  );

  // Expected HOLD (when ACTIVE_HIGH=1): all rails healthy => no fault
  p_all_healthy_ok: assert property (
      @(posedge clk) disable iff (!rst_n)
      (v0 >= V_MIN && v1 >= V_MIN && v2 >= V_MIN) |-> (!any_fault)
  );

  // Expected FAIL: channel 2 drooping below V_MIN raises any_fault
  p_no_fault_ever: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!any_fault)
  );
`endif
endmodule
