// SPDX-License-Identifier: MIT
// User-defined nettype (UDN) hierarchical stress benchmark:
//   - 3-level hierarchy (`udn_multi_hier_bus_stress -> udn_bus_fabric -> udn_drv_slice`)
//     connected via `inout EEnet` (Thevenin {V, R}) ports across 4 generated driver slices
//     plus a resistive load and an unpacked array of `EEnet` rails.
//   - Custom resolution function using dynamic array `.size()`, `foreach`, local struct,
//     and recursive helper function (testing configurable `max_inline_depth` & `max_loop_iterations`).
//   - Proves exact convex-hull voltage bounds across active drivers, tri-state (R==0)
//     isolation, and catches single-driver over-voltage fault.

package udn_hier_pkg;
  typedef struct {
    real V;
    real R; // R <= 0.0 represents Hi-Z (disconnected driver)
  } ee_struct_t;

  // Recursive helper summing integer weights (exercises function inline depth).
  function automatic int rec_popcount(input logic [3:0] mask, input int bit_idx);
    if (bit_idx < 0)
      return 0;
    else
      return (mask[bit_idx] ? 1 : 0) + rec_popcount(mask, bit_idx - 1);
  endfunction

  function automatic ee_struct_t ee_thevenin_resolve(input ee_struct_t drv[]);
    ee_struct_t res;
    real g_sum;
    real i_sum;
    g_sum = 0.0;
    i_sum = 0.0;
    foreach (drv[k]) begin
      if (drv[k].R > 0.0) begin
        g_sum = g_sum + (1.0 / drv[k].R);
        i_sum = i_sum + (drv[k].V / drv[k].R);
      end
    end
    if (g_sum > 0.0) begin
      res.V = i_sum / g_sum;
      res.R = 1.0 / g_sum;
    end else begin
      res.V = 0.0;
      res.R = 0.0;
    end
    return res;
  endfunction

  nettype ee_struct_t EEnet with ee_thevenin_resolve;
endpackage

module udn_drv_slice import udn_hier_pkg::*; #(
    parameter real R_ON = 100.0
) (
    input  logic en,
    input  real  v_src,
    inout  EEnet bus_node
);
  assign bus_node = en ? ee_struct_t'{V: v_src, R: R_ON}
                       : ee_struct_t'{V: 0.0,   R: 0.0};
endmodule

module udn_bus_fabric import udn_hier_pkg::*; (
    input  logic [3:0] drv_en,
    input  real        v_drv [0:3],
    inout  EEnet       shared_bus
);
  genvar g;
  generate
    for (g = 0; g < 4; g = g + 1) begin : g_drv
      udn_drv_slice #(.R_ON(100.0)) u_slice (
          .en      (drv_en[g]),
          .v_src   (v_drv[g]),
          .bus_node(shared_bus)
      );
    end
  endgenerate
endmodule

module udn_multi_hier_bus_stress (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [3:0] drv_en,
    input  real        v_drv [0:3],
    input  logic       load_en,
    output real        bus_v,
    output real        bus_r,
    output logic [2:0] active_cnt,
    output real        rail0_v,
    output real        rail1_v
);
  import udn_hier_pkg::*;

  EEnet shared_bus;
  EEnet rails [0:1];

  // 4 hierarchical generated drivers through intermediate `udn_bus_fabric`.
  udn_bus_fabric u_fabric (
      .drv_en    (drv_en),
      .v_drv     (v_drv),
      .shared_bus(shared_bus)
  );

  // Pull-down resistive load on the shared analog bus (100 Ohm to 0 V when enabled).
  assign shared_bus = load_en ? ee_struct_t'{V: 0.0, R: 100.0}
                              : ee_struct_t'{V: 0.0, R: 0.0};

  // Whole unpacked array of resolved EEnet rails driven by two aggregate sources!
  assign rails = '{ee_struct_t'{V: 1.8, R: 50.0}, ee_struct_t'{V: 3.0, R: 100.0}};
  assign rails = '{ee_struct_t'{V: 1.8, R: 50.0}, ee_struct_t'{V: 1.0, R: 100.0}};

  assign bus_v   = shared_bus.V;
  assign bus_r   = shared_bus.R;
  assign rail0_v = rails[0].V;
  assign rail1_v = rails[1].V;

  int pop_tmp;
  assign pop_tmp    = rec_popcount(drv_en, 3);
  assign active_cnt = pop_tmp[2:0];

  // Track peak observed bus voltage in a stateful register.
  real peak_v;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      peak_v <= 0.0;
    else if (bus_v > peak_v)
      peak_v <= bus_v;
  end

`ifdef FORMAL
  always_comb begin
    assume (v_drv[0] >= 0.5 && v_drv[0] <= 2.5);
    assume (v_drv[1] >= 0.5 && v_drv[1] <= 2.5);
    assume (v_drv[2] >= 0.5 && v_drv[2] <= 2.5);
    assume (v_drv[3] >= 0.5 && v_drv[3] <= 2.5);
  end

  // 1. Convex-hull Thevenin voltage bound: bus_v NEVER exceeds max driver 2.5 V or drops below 0.0 V!
  p_bus_convex_hull: assert property (
      @(posedge clk) disable iff (!rst_n)
      bus_v >= 0.0 && bus_v <= 2.5
  );

  // 2. When all 4 drivers and load are Hi-Z, resolved bus is (V=0, R=0).
  p_hiz_gives_zero: assert property (
      @(posedge clk) disable iff (!rst_n)
      (drv_en == 4'b0000 && !load_en) |-> (bus_v == 0.0 && bus_r == 0.0)
  );

  // 3. When exactly 1 driver (drv 0) is active and load is off, bus_v == v_drv[0] and bus_r == 100.
  p_single_driver_exact: assert property (
      @(posedge clk) disable iff (!rst_n)
      (drv_en == 4'b0001 && !load_en) |-> (bus_v == v_drv[0] && bus_r == 100.0)
  );

  // 4. When all 4 drivers are active and load is off, parallel R == 25.0 Ohm!
  p_all4_parallel_r25: assert property (
      @(posedge clk) disable iff (!rst_n)
      (drv_en == 4'b1111 && !load_en) |-> (bus_r == 25.0)
  );

  // 5. Unpacked array of EEnet rails resolves exact parallel Thevenin average!
  p_rail_array_exact: assert property (
      @(posedge clk) disable iff (!rst_n)
      (rail0_v == 1.8) && (rail1_v == 2.0)
  );

  // 6. Stateful peak_v never exceeds 2.5 V (PROVEN unboundedly).
  p_peak_bounded: assert property (
      @(posedge clk) disable iff (!rst_n)
      peak_v >= 0.0 && peak_v <= 2.5
  );

  // 7. Recursive popcount matches driver count <= 4.
  p_popcount_le_4: assert property (
      @(posedge clk) disable iff (!rst_n)
      active_cnt <= 3'd4
  );

  // 8. False claim: asserts bus_v <= 1.5 V even when drivers can drive 2.5 V (FAILS at t=0!).
  p_false_bus_cap_1v5: assert property (
      @(posedge clk) disable iff (!rst_n)
      bus_v <= 1.5
  );

  // 9. Cover: 2 drivers active + load_en yields exact parallel R = 100/3.
  c_two_drv_plus_load: cover property (
      @(posedge clk) disable iff (!rst_n)
      (active_cnt == 3'd2) && load_en && (bus_v >= 1.2)
  );
`endif
endmodule
