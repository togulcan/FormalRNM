// SPDX-License-Identifier: MIT
// Guarded immediate cover and assert statements inside always_comb if/case branches.
module immediate_cover_and_vacuity (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [1:0] mode,
    input  real        vin,
    output real        vout
);
  always_comb begin
    assume (vin >= 0.0 && vin <= 3.0);
    assume (mode != 2'd3);

    case (mode)
      2'd0:    vout = vin;
      2'd1:    vout = vin * 0.5;
      2'd2:    vout = vin + 0.25;
      default: vout = -1.0;
    endcase

`ifdef FORMAL
    if (mode == 2'd2) begin
      c_boost_high: cover (vout > 3.1);
      p_boost_bounded: assert (vout <= 3.25);
    end

    if (mode == 2'd3) begin
      c_blocked_mode3: cover (vout < 0.0);
      p_blocked_mode3: assert (vout >= 0.0);
    end
`endif
  end
endmodule
