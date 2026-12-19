// SPDX-License-Identifier: MIT
// Combined analog brownout detector + 4-cycle digital watchdog timer.
module brownout_watchdog #(
    parameter real V_BROWNOUT = 2.20
) (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       kick,
    input  real        vdd,
    output logic       brownout,
    output logic [2:0] wdt_cnt,
    output logic       sys_rst
);
  assign brownout = (vdd < V_BROWNOUT);

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      wdt_cnt <= 3'd0;
      sys_rst <= 1'b0;
    end else begin
      if (kick)
        wdt_cnt <= 3'd0;
      else if (wdt_cnt < 3'd4)
        wdt_cnt <= wdt_cnt + 3'd1;

      if (brownout || (!kick && wdt_cnt == 3'd3))
        sys_rst <= 1'b1;
      else
        sys_rst <= 1'b0;
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (vdd >= 0.0 && vdd <= 3.6);
  end

  // Expected HOLD: analog brownout always asserts sys_rst next cycle even if kicked
  p_brownout_overrides_kick: assert property (
      @(posedge clk) disable iff (!rst_n)
      brownout |=> sys_rst
  );

  // Expected HOLD: missing 4th consecutive kick triggers watchdog reset next cycle
  p_wdt_timeout_resets: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!kick && wdt_cnt == 3'd3) |=> sys_rst
  );

  // Expected FAIL: kicking alone does NOT prevent sys_rst because vdd can brown out
  p_kick_prevents_reset: assert property (
      @(posedge clk) disable iff (!rst_n)
      kick |=> (!sys_rst)
  );
`endif
endmodule
