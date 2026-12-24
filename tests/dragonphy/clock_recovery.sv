// SPDX-License-Identifier: MIT
//
// DragonPHY's clock recovery loop (mm_cdr with its phase detector mm_pd) behind 16 ideal ADCs.
module clock_recovery import const_pack::*; #(
    parameter bit EN_CLAMP = 1'b1
) (
    input  logic               clk,
    input  logic               rstb,
    input  logic               ramp_clock,
    input  real                vin [Nti-1:0],
    input  logic signed [31:0] clamp,        // largest phase step per cycle
    input  logic               invert,
    input  logic               en_freq_est,
    output logic [Npi-1:0]     pi_ctl [Nout-1:0]
);
  logic signed [Nadc-1:0] din [Nti-1:0];
  logic                   freq_lvl_cross;
  cdr_debug_intf          debug ();

  for (genvar i = 0; i < Nti; i++) begin : adc
    assign din[i] = vin[i] >= 1.0 ? 8'sd127 : vin[i] <= -1.0 ? -8'sd127 : $rtoi(vin[i] * 127.0);
  end

  assign debug.pd_offset_ext = 0;
  assign debug.Kp            = 4;
  assign debug.Ki            = 1;
  assign debug.Kr            = 0;
  assign debug.en_ext_pi_ctl = 0;
  assign debug.ext_pi_ctl    = 0;
  assign debug.en_freq_est   = en_freq_est;
  assign debug.en_ramp_est   = 0;
  assign debug.sel_inp_mux   = 0;
  assign debug.sample_state  = 0;
  assign debug.invert        = invert;
  assign debug.cdr_en_clamp  = EN_CLAMP;
  assign debug.cdr_clamp_amt = clamp;

  mm_cdr cdr_i (.din, .ramp_clock, .clk, .ext_rstb(rstb), .pi_ctl, .freq_lvl_cross,
                .cdbg_intf_i(debug.cdr));
endmodule

module clock_recovery_checks (
    input logic               clk, ext_rstb,
    input logic signed [31:0] clamp,
    input logic signed [9:0]  pd_phase_error,
    input logic signed [29:0] clamp_min, clamp_max, phase_update_clamped, phase_est_q
);
  default clocking @(posedge clk); endclocking
  default disable iff (!ext_rstb);

  m_clamp: assume property (clamp >= 0 && clamp <= 1000 && $stable(clamp));

  // The range that the comment in mm_pd.sv claims for the phase detector without offset.
  a_detector_range: assert property (pd_phase_error >= -256 && pd_phase_error <= 256);
  a_symmetric:      assert property (clamp_min == -clamp_max);
  a_phase_step:     assert property (phase_update_clamped >= -1000 && phase_update_clamped <= 1000);
  c_phase_moves:    cover property (phase_est_q == 100);
endmodule

bind mm_cdr clock_recovery_checks checks (.clamp(cdbg_intf_i.cdr_clamp_amt), .*);
