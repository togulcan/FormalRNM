// SPDX-License-Identifier: MIT
// Stress Regression: 6-driver binary-weighted EEnet DAC via `generate` loop,
// 3-level `inout` hierarchy readback, 100% high-Z fallback (g_sum == 0.0),
// undriven top-level `inout EEnet` port, and `$past` monotonicity proof.

package r2r_eenet_pkg;
  typedef struct {
    real V;
    real R;
  } ee_thevenin_t;

  function automatic ee_thevenin_t ee_resolve(input ee_thevenin_t drv[]);
    real g_sum = 0.0;
    real i_sum = 0.0;
    foreach (drv[i]) begin
      if (drv[i].R > 0.0) begin
        real g = 1.0 / drv[i].R;
        g_sum += g;
        i_sum += drv[i].V * g;
      end
    end
    if (g_sum > 0.0)
      return '{V: i_sum / g_sum, R: 1.0 / g_sum};
    return '{V: 0.0, R: 0.0};
  endfunction

  nettype ee_thevenin_t EEnet with ee_resolve;
endpackage

module dac_bit_drv import r2r_eenet_pkg::*; #(
    parameter real R_WEIGHT = 100.0,
    parameter real V_FULL   = 3.15
) (
    inout EEnet bus,
    input logic en,
    input logic bit_val
);
  assign bus = en ? '{V: bit_val ? V_FULL : 0.0, R: R_WEIGHT}
                  : '{V: 0.0, R: 0.0};
endmodule

module sense_leaf import r2r_eenet_pkg::*; (
    inout  EEnet pin,
    output real  v_out
);
  assign v_out = pin.V;
endmodule

module sense_mid import r2r_eenet_pkg::*; (
    inout  EEnet bus,
    output real  v_out
);
  sense_leaf u_leaf (.pin(bus), .v_out(v_out));
endmodule

module sense_wrap import r2r_eenet_pkg::*; (
    inout  EEnet bus,
    output real  v_out
);
  sense_mid u_mid (.bus(bus), .v_out(v_out));
endmodule

module udn_r2r_dac_ladder import r2r_eenet_pkg::*; (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       dac_en,
    input  logic       step_en,
    inout  EEnet       ext_ref,
    output logic [5:0] code,
    output real        v_bus,
    output real        r_bus,
    output real        v_leaf,
    output real        ext_v
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      code <= 6'd0;
    else if (step_en && code < 6'd63)
      code <= code + 6'd1;
  end

  EEnet dac_node;

  // 6 binary-weighted drivers instantiated via generate loop:
  //   g=5 (MSB): R = 100 Ohm  (G = 32/3200)
  //   ...
  //   g=0 (LSB): R = 3200 Ohm (G =  1/3200)
  //   Sum G = 63/3200, V_FULL = 3.15 V => V_bus = 0.05 * code exactly!
  genvar g;
  generate
    for (g = 0; g < 6; g = g + 1) begin : gen_bit
      localparam real R_BIT = 100.0 * $itor(1 << (5 - g));
      dac_bit_drv #(
          .R_WEIGHT(R_BIT),
          .V_FULL(3.15)
      ) u_bit (
          .bus(dac_node),
          .en(dac_en),
          .bit_val(code[g])
      );
    end
  endgenerate

  // 3-level inout readback hierarchy: top -> sense_wrap -> sense_mid -> sense_leaf.
  sense_wrap u_sense (.bus(dac_node), .v_out(v_leaf));

  assign v_bus = dac_node.V;
  assign r_bus = dac_node.R;
  assign ext_v = ext_ref.V;

`ifdef FORMAL
  always_comb begin
    a_ext_ref: assume (ext_ref.V >= 0.0 && ext_ref.V <= 3.3);
  end

  // Exact linear transfer function across all 64 digital codes (6-driver EEnet resolution!).
  p_exact_transfer: assert property (@(posedge clk)
      dac_en |-> (v_bus == $itor(code) * 0.05));

  // All 6 drivers disabled (R == 0.0): hits g_sum == 0.0 high-Z fallback cleanly.
  p_highz_fallback: assert property (@(posedge clk)
      !dac_en |-> (v_bus == 0.0 && r_bus == 0.0));

  // 3-level inout hierarchy reads the exact resolved bus voltage.
  p_3level_inout_readback: assert property (@(posedge clk)
      v_leaf == v_bus);

  // Undriven top-level inout EEnet respects external assumption.
  p_ext_ref_in_range: assert property (@(posedge clk)
      ext_v >= 0.0 && ext_v <= 3.3);

  // Monotonicity on upward code step while enabled.
  p_monotonic_step: assert property (@(posedge clk) disable iff (!rst_n)
      (dac_en && $past(dac_en) && code > $past(code)) |-> (v_bus > $past(v_bus)));

  // False tighter bound: code reaches 5 -> v_bus == 0.25 V > 0.20 V (expected FAIL at cycle 5).
  p_below_0v2_fail: assert property (@(posedge clk) disable iff (!rst_n)
      v_bus <= 0.20);

  c_highz_to_active: cover property (@(posedge clk) disable iff (!rst_n)
      !dac_en ##1 (dac_en && code >= 6'd3));
`endif
endmodule
