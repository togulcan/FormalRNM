// SPDX-License-Identifier: MIT
// SV-RNM Regression Design 43: Unpacked structs (ee_net_t), packed status structs,
// fixed-size unpacked struct arrays, submodule struct ports, and assignment patterns.

typedef struct {
  real V;
  real I;
} ee_net_t;

typedef struct packed {
  logic       ok;
  logic [2:0] code;
} status_t;

module rnm_ldo_cell (
    input  ee_net_t vin_net,
    output ee_net_t vout_net
);
  always_comb begin
    if (vin_net.V > 1.8)
      vout_net = '{V: 1.8, I: vin_net.I};
    else
      vout_net = '{V: vin_net.V, I: vin_net.I};
  end
endmodule

module rnm_struct_and_arrays (
    input  logic     clk,
    input  logic     rst_n,
    input  ee_net_t  src_rails [0:1],
    output ee_net_t  reg_rails [0:1],
    output status_t  status
);
  rnm_ldo_cell u_ldo0 (.vin_net(src_rails[0]), .vout_net(reg_rails[0]));
  rnm_ldo_cell u_ldo1 (.vin_net(src_rails[1]), .vout_net(reg_rails[1]));

  logic all_ok;
  logic [2:0] fault_code;

  always_comb begin
    all_ok = 1'b1;
    fault_code = 3'd0;
    for (int i = 0; i < 2; i++) begin
      if (reg_rails[i].V < 1.0) begin
        all_ok = 1'b0;
        fault_code = fault_code | (3'd1 << i);
      end
    end
    status = '{ok: all_ok, code: fault_code};
  end

`ifdef FORMAL
  always_comb begin
    a_r0_v: assume (src_rails[0].V >= 0.0 && src_rails[0].V <= 3.3);
    a_r1_v: assume (src_rails[1].V >= 0.0 && src_rails[1].V <= 3.3);
    a_r0_i: assume (src_rails[0].I >= 0.0 && src_rails[0].I <= 0.5);
    a_r1_i: assume (src_rails[1].I >= 0.0 && src_rails[1].I <= 0.5);
  end

  // Both regulated rails are clamped at <= 1.8 V.
  p_rails_clamped: assert property (@(posedge clk)
      reg_rails[0].V <= 1.8 && reg_rails[1].V <= 1.8);

  // When status.ok is asserted, status.code must be 0.
  p_ok_implies_zero_code: assert property (@(posedge clk)
      status.ok |-> (status.code == 3'd0));

  // Unjustified assertion: rail 0 can drop below 1.0 V (expected FAIL).
  p_always_ok_fail: assert property (@(posedge clk) status.ok);

  // Cover both rails ok and both rails faulted (code == 2'b11 = 3).
  c_all_ok:     cover property (@(posedge clk) status.ok && status.code == 3'd0);
  c_dual_fault: cover property (@(posedge clk) !status.ok && status.code == 3'd3);
`endif
endmodule
