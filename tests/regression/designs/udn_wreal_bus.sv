// SPDX-License-Identifier: MIT
// SV-RNM Regression Design: User-defined `real` nettypes (`wrealavg`, `wrealsum`)
// with resolution functions using `foreach`, `.size()`, `$itor`, net initializers,
// and bidirectional `inout` ports across submodules.

package wreal_bus_pkg;
  function automatic real avg_resolve(input real drv[]);
    real acc = 0.0;
    foreach (drv[i])
      acc += drv[i];
    return acc / $itor(drv.size());
  endfunction

  function automatic real sum_resolve(input real drv[]);
    real acc = 0.0;
    for (int i = 0; i < drv.size(); i++)
      acc += drv[i];
    return acc;
  endfunction

  nettype real wrealavg with avg_resolve;
  nettype real wrealsum with sum_resolve;
endpackage

module v_driver import wreal_bus_pkg::*; (
    inout wrealavg v_bus,
    input real     v_in
);
  assign v_bus = v_in;
endmodule

module i_driver import wreal_bus_pkg::*; (
    inout wrealsum i_bus,
    input real     i_in
);
  assign i_bus = i_in;
endmodule

module bus_observer import wreal_bus_pkg::*; (
    inout  wrealavg v_bus,
    output logic    over_2v
);
  assign over_2v = (v_bus > 2.0);
endmodule

module udn_wreal_bus import wreal_bus_pkg::*; (
    input  logic clk,
    input  real  v1,
    input  real  v2,
    input  real  i1,
    input  real  i2,
    output real  v_resolved,
    output real  i_resolved,
    output real  v_bias_out,
    output logic over_2v
);
  wrealavg v_bus;
  wrealsum i_bus;
  wrealavg v_bias = 1.5;

  v_driver     u_v1  (.v_bus(v_bus), .v_in(v1));
  v_driver     u_v2  (.v_bus(v_bus), .v_in(v2));
  bus_observer u_obs (.v_bus(v_bus), .over_2v(over_2v));

  i_driver u_i1 (.i_bus(i_bus), .i_in(i1));
  i_driver u_i2 (.i_bus(i_bus), .i_in(i2));

  assign v_resolved = v_bus;
  assign i_resolved = i_bus;
  assign v_bias_out = v_bias;

`ifdef FORMAL
  always_comb begin
    a_v1: assume (v1 >= 0.0 && v1 <= 3.0);
    a_v2: assume (v2 >= 0.0 && v2 <= 3.0);
    a_i1: assume (i1 >= 0.0 && i1 <= 0.5);
    a_i2: assume (i2 >= 0.0 && i2 <= 0.5);
  end

  // Exact average resolution across two inout voltage drivers.
  p_avg_exact: assert property (@(posedge clk)
      v_resolved == 0.5 * (v1 + v2));

  // Exact sum resolution across two inout current drivers.
  p_sum_exact: assert property (@(posedge clk)
      i_resolved == (i1 + i2));

  // Passive inout observer reads the resolved bus voltage.
  p_observer_matches: assert property (@(posedge clk)
      over_2v == (v_resolved > 2.0));

  // Net declaration initializer resolves cleanly through single-driver wrealavg.
  p_bias_init: assert property (@(posedge clk)
      v_bias_out == 1.5);

  // Sum of two [0, 0.5] A sources never exceeds 1.0 A.
  p_i_bound: assert property (@(posedge clk)
      i_resolved <= 1.0);

  // Tighter bound fails (v1 = v2 = 3.0 -> v_resolved = 3.0 > 2.5).
  p_v_below_2v5_fail: assert property (@(posedge clk)
      v_resolved <= 2.5);

  c_over_2v_hit: cover property (@(posedge clk) over_2v && i_resolved >= 0.8);
`endif
endmodule
