// SPDX-License-Identifier: MIT
//
// Benchmark example: 4-bit Binary-Weighted DAC with Digital Ramp Counter.
//
// Exercises the digital-to-analog domain bridge (`$itor`) and linear real
// arithmetic:
//   vout = $itor(code) * V_LSB + V_OFFSET
//   code in [0..15] => vout in [0.05 V .. 1.55 V]
module dac_ramp_checker #(
    parameter real V_LSB    = 0.10,
    parameter real V_OFFSET = 0.05
) (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       en,
    output logic [3:0] code,
    output real        vout,
    output logic       over_1v
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      code <= 4'd0;
    else if (en)
      code <= code + 4'd1;
  end

  always_comb begin
    vout    = $itor(code) * V_LSB + V_OFFSET;
    over_1v = (vout > 1.0);
  end

`ifdef FORMAL
  // Expected PASS (UNSAT): output always stays within [0.05 V, 1.55 V]
  p_vout_in_range: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout >= 0.05 && vout <= 1.55)
  );

  // Expected PASS (UNSAT): vout > 1.0 V requires code >= 10 (10*0.1 + 0.05 = 1.05 V)
  p_over_1v_implies_code_ge_10: assert property (
      @(posedge clk) disable iff (!rst_n)
      over_1v |-> (code >= 4'd10)
  );

  // Expected FAIL (SAT): violated when code reaches 12 (vout = 1.25 V > 1.20 V)
  p_never_exceeds_1v2: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vout <= 1.20)
  );
`endif
endmodule
