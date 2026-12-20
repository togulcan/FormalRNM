// SPDX-License-Identifier: MIT
// SV-RNM Regression Design: Package-defined Cadence-style `EEnet` struct nettype
// (`{real V; real R;}`) with Norton/Thevenin parallel resolution across 2-level
// `inout` hierarchy, high-Z (R == 0.0) switchable load, net arrays, and `wand`.

package eenet_pkg;
  typedef struct {
    real V;
    real R;
  } ee_thevenin_t;

  // Parallel Thevenin/Norton resolution:
  //   R > 0.0 => active driver with conductance G = 1/R and Norton current V*G.
  //   R == 0.0 => disconnected / high-Z driver (ignored).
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

module thevenin_cell import eenet_pkg::*; (
    inout  EEnet pin,
    input  real  v_src,
    input  real  r_src,
    output real  local_v
);
  assign pin = '{V: v_src, R: r_src};
  assign local_v = pin.V;
endmodule

module driver_wrapper import eenet_pkg::*; (
    inout  EEnet bus,
    input  real  v_src,
    input  real  r_src,
    output real  local_v
);
  thevenin_cell u_cell (.pin(bus), .v_src(v_src), .r_src(r_src), .local_v(local_v));
endmodule

module udn_eenet_thevenin import eenet_pkg::*; (
    input  logic clk,
    input  logic load_en,
    input  logic pg_a,
    input  logic pg_b,
    output real  v_node,
    output real  r_node,
    output real  v_at_leaf,
    output real  rail0_v,
    output logic pg_wired_and
);
  EEnet node;

  // 2-level inout pull-up (3.3 V through 100 Ohm) + switchable 100 Ohm pull-down to 0 V.
  driver_wrapper u_pullup (
      .bus(node),
      .v_src(3.3),
      .r_src(100.0),
      .local_v(v_at_leaf)
  );
  assign node = load_en ? '{V: 0.0, R: 100.0} : '{V: 0.0, R: 0.0};

  assign v_node = node.V;
  assign r_node = node.R;

  // Whole-array multi-driver resolution on unpacked array of EEnet nets:
  //   rails[0]: 3.0 V via 100 Ohm || 0.0 V via 200 Ohm => exact 2.0 V
  //   rails[1]: 1.8 V via 50 Ohm  || 1.8 V via 50 Ohm  => exact 1.8 V, 25 Ohm
  EEnet rails [0:1];
  assign rails = '{'{V: 3.0, R: 100.0}, '{V: 1.8, R: 50.0}};
  assign rails = '{'{V: 0.0, R: 200.0}, '{V: 1.8, R: 50.0}};
  assign rail0_v = rails[0].V;

  // Built-in multi-driver `wand` net for open-drain power-good bus.
  wand pg_bus;
  assign pg_bus = pg_a;
  assign pg_bus = pg_b;
  assign pg_wired_and = pg_bus;

`ifdef FORMAL
  // Open load (high-Z): node equals pull-up (3.3 V, 100 Ohm).
  p_open_load: assert property (@(posedge clk)
      !load_en |-> (v_node == 3.3 && r_node == 100.0));

  // Active 100 Ohm / 100 Ohm divider: exact 1.65 V and 50 Ohm parallel resistance.
  p_loaded_divider: assert property (@(posedge clk)
      load_en |-> (v_node == 1.65 && r_node == 50.0));

  // Leaf submodule reading `pin.V` via 2-level `inout` sees exact resolved voltage.
  p_inout_readback: assert property (@(posedge clk)
      v_at_leaf == v_node);

  // Unequal 100 Ohm / 200 Ohm divider on EEnet array element yields exact 2.0 V.
  p_rail0_divider: assert property (@(posedge clk)
      rail0_v == 2.0);

  // Built-in `wand` combines open-drain power-good drivers.
  p_wand_exact: assert property (@(posedge clk)
      pg_wired_and == (pg_a & pg_b));

  // False property: node drops to 1.65 V when load_en == 1 (expected FAIL with CEX).
  p_always_above_2v_fail: assert property (@(posedge clk)
      v_node >= 2.0);

  c_loaded_state: cover property (@(posedge clk)
      load_en && (v_node == 1.65) && pg_wired_and);
`endif
endmodule
