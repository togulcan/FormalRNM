// SPDX-License-Identifier: MIT
// Over-temperature protection with 3-cycle digital debounce counter and cooldown hysteresis.
module thermal_shutdown #(
    parameter real T_TRIP = 120.0,
    parameter real T_COOL = 100.0
) (
    input  logic       clk,
    input  logic       rst_n,
    input  real        temp_c,
    output logic       over_temp,
    output logic [1:0] hot_cnt,
    output logic       shutdown
);
  assign over_temp = (temp_c >= T_TRIP);

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      hot_cnt  <= 2'd0;
      shutdown <= 1'b0;
    end else begin
      if (over_temp) begin
        if (hot_cnt < 2'd3)
          hot_cnt <= hot_cnt + 2'd1;
      end else begin
        hot_cnt <= 2'd0;
      end

      if (hot_cnt == 2'd2 && over_temp)
        shutdown <= 1'b1;
      else if (temp_c <= T_COOL)
        shutdown <= 1'b0;
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (temp_c >= -40.0 && temp_c <= 150.0);
  end

  // Expected HOLD: shutdown cannot fire on the very first hot cycle (hot_cnt == 0)
  p_debounced_first_cycle: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!shutdown && hot_cnt == 2'd0) |=> (!shutdown)
  );

  // Expected HOLD: 3rd consecutive hot cycle always asserts shutdown next cycle
  p_third_hot_cycle_trips: assert property (
      @(posedge clk) disable iff (!rst_n)
      (hot_cnt == 2'd2 && over_temp) |=> shutdown
  );

  // Expected HOLD: cooling to <= 100 C always clears shutdown next cycle
  p_cooldown_clears: assert property (
      @(posedge clk) disable iff (!rst_n)
      (temp_c <= T_COOL) |=> (!shutdown)
  );

  // Expected FAIL: T_TRIP is 120 C, so 122 C can still trigger shutdown after 3 cycles
  p_never_trips_below_125c: assert property (
      @(posedge clk) disable iff (!rst_n)
      (temp_c < 125.0) |-> (!shutdown)
  );
`endif
endmodule
