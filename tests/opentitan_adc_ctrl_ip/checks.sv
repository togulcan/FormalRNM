// SPDX-License-Identifier: MIT
//
// Checks the complete controller from the bus and the analog pins to the wake-up.
`include "lemma.svh"

module adc_ctrl_checks
  import adc_ctrl_pkg::*;
#(
    parameter int MIN_POWERUP = 6
) (
    input logic                  clk, rst_n,
    input real                   a0, a1,
    input tlul_pkg::tl_h2d_t     tl_i,
    input tlul_pkg::tl_d2h_t     tl_o,
    input ast_pkg::adc_ast_req_t req,
    input ast_pkg::adc_ast_rsp_t rsp,
    input logic                  wkup
);
  default clocking @(posedge clk); endclocking
  default disable iff (!rst_n);

  // --- Bus: a write counts if the response one cycle later reports no error ---------------------
  wire bus_write = tl_i.a_valid && tl_o.a_ready &&
                   tl_i.a_opcode inside {tlul_pkg::PutFullData, tlul_pkg::PutPartialData};
  logic        wr_pending;
  logic [4:0]  wr_index;
  logic [31:0] wr_data;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      wr_pending <= 1'b0; wr_index <= '0; wr_data <= '0;
    end else begin
      wr_pending <= bus_write; wr_index <= tl_i.a_address[6:2]; wr_data <= tl_i.a_data;
    end
  end
  wire wr_done = wr_pending && !tl_o.d_error;

  // The only rule for software (besides OpenTitan's own: no sample count of 0): it never writes a
  // power-up time below MIN_POWERUP to ADC_PD_CTL. The voltages may change in every cycle.
  always_comb m_powerup: assume (!(bus_write && tl_i.a_address[6:2] == 5) ||
                                 tl_i.a_data[7:4] >= MIN_POWERUP);
  always_comb m_range0: assume (a0 >= 0.0 && a0 <= 2.3);
  always_comb m_range1: assume (a1 >= 0.0 && a1 <= 2.3);

  // --- Controller -------------------------------------------------------------------------------
  wire [4:0]  state     = dut.u_adc_ctrl_core.u_adc_ctrl_fsm.fsm_state_q;
  wire [3:0]  pwrup_cnt = dut.u_adc_ctrl_core.u_adc_ctrl_fsm.pwrup_timer_cnt_q;
  wire [15:0] np_cnt    = dut.u_adc_ctrl_core.u_adc_ctrl_fsm.np_sample_cnt_q;
  wire [9:0]  val0      = dut.u_adc_ctrl_core.chn0_val;
  wire [9:0]  val1      = dut.u_adc_ctrl_core.chn1_val;
  wire [7:0]  match     = dut.u_adc_ctrl_core.match_pulse;

  // The voltages that the ADC sampled for the two result registers.
  real a0_q, a1_q, v0, v1;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      a0_q <= 0.0; a1_q <= 0.0; v0 <= 0.0; v1 <= 0.0;
    end else begin
      a0_q <= a0; a1_q <= a1;
      if (dut.reg2hw.adc_fsm_rst.q) begin
        v0 <= 0.0; v1 <= 0.0;
      end else if (rsp.data_valid) begin
        if (req.channel_sel == 2'b01) v0 <= a0_q;
        if (req.channel_sel == 2'b10) v1 <= a1_q;
      end
    end
  end

  `LEMMA(2, l_powerup_time, dut.u_reg.aon_adc_pd_ctl_qs[7:4] >= MIN_POWERUP &&
                            dut.u_reg.u_adc_pd_ctl_cdc.src_q[7:4] >= MIN_POWERUP)
  `LEMMA(2, l_powerup_count, state inside {PWRUP, LP_PWRUP} || pwrup_cnt == 0)
  `LEMMA(4, l_sample_count, state inside {NP_0, NP_021, NP_1, NP_EVAL, NP_DONE} || np_cnt == 0)
  `LEMMA(8, l_value0, val0 * 2.3 / 1023.0 <= v0 && v0 < (val0 + 1) * 2.3 / 1023.0)
  `LEMMA(8, l_value1, val1 * 2.3 / 1023.0 <= v1 && v1 < (val1 + 1) * 2.3 / 1023.0)
  `LEMMA(16, l_interrupt, dut.u_adc_ctrl_core.u_adc_ctrl_intr.u_match_sync.checks.ok)

  // The "one-shot done" pulse has left its synchronizer before the next one can start.
  wire done_level = dut.u_adc_ctrl_core.u_oneshot_done_sync.src_level;
  wire done_sync1 = dut.u_adc_ctrl_core.u_oneshot_done_sync.prim_flop_2sync.intq;
  wire done_sync2 = dut.u_adc_ctrl_core.u_oneshot_done_sync.dst_level;
  wire done_last  = dut.u_adc_ctrl_core.u_oneshot_done_sync.dst_level_q;
  wire [2:0] done = {done_level ^ done_sync1, done_sync1 ^ done_sync2, done_sync2 ^ done_last};
  `LEMMA(32, l_oneshot, $onehot0(done) && (done == 0 || state == PWRDN ||
         state == PWRUP && !done[2] && (!done[1] || pwrup_cnt == 0) &&
         (!done[0] || pwrup_cnt <= 1)))

  // --- Filter registers, from the bus to the controller -----------------------------------------
  // The register block takes over exactly those writes that the bus reports as successful.
  logic [15:0] accepted;
  wire  [15:0] succeeded;
  for (genvar i = 0; i < 16; i++) begin : g_succeeded
    assign succeeded[i] = wr_done && wr_index == 9 + i; // ADC_CHN0_FILTER_CTL_0 is register 9
  end
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) accepted <= '0;
    else accepted <= {dut.u_reg.adc_chn1_filter_ctl_7_we, dut.u_reg.adc_chn1_filter_ctl_6_we,
                      dut.u_reg.adc_chn1_filter_ctl_5_we, dut.u_reg.adc_chn1_filter_ctl_4_we,
                      dut.u_reg.adc_chn1_filter_ctl_3_we, dut.u_reg.adc_chn1_filter_ctl_2_we,
                      dut.u_reg.adc_chn1_filter_ctl_1_we, dut.u_reg.adc_chn1_filter_ctl_0_we,
                      dut.u_reg.adc_chn0_filter_ctl_7_we, dut.u_reg.adc_chn0_filter_ctl_6_we,
                      dut.u_reg.adc_chn0_filter_ctl_5_we, dut.u_reg.adc_chn0_filter_ctl_4_we,
                      dut.u_reg.adc_chn0_filter_ctl_3_we, dut.u_reg.adc_chn0_filter_ctl_2_we,
                      dut.u_reg.adc_chn0_filter_ctl_1_we, dut.u_reg.adc_chn0_filter_ctl_0_we};
  end
  `LEMMA(64, l_accepted, accepted == succeeded)

  // cfg0 and cfg1 are what software wrote last. The value is either on its way through the clock
  // crossing or has arrived.
  logic [31:0] cfg0 [8], cfg1 [8];
  logic [7:0]  busy0, busy1;
`define CONFIG(CH, K)                                                                             \
  assign busy``CH[K] = dut.u_reg.adc_chn``CH``_filter_ctl_``K``_busy;                             \
  if (1) begin : g_config``CH``_``K                                                               \
    logic [31:0] last;                                                                            \
    assign cfg``CH[K] = (succeeded[8 * CH + K] ? wr_data : last) & 32'h8ffc1ffc;                  \
    always_ff @(posedge clk or negedge rst_n)                                                     \
      if (!rst_n) last <= '0;                                                                     \
      else last <= cfg``CH[K];                                                                    \
    wire on_the_way = |dut.u_reg.u_adc_chn``CH``_filter_ctl_``K``_cdc.checks.req;                 \
    `LEMMA(128, l_config,                                                                         \
           (!on_the_way || dut.u_reg.u_adc_chn``CH``_filter_ctl_``K``_cdc.txn_bits_q[2]) &&       \
           cfg``CH[K] == (on_the_way ? dut.u_reg.u_adc_chn``CH``_filter_ctl_``K``_cdc.src_q :     \
                                       dut.u_reg.aon_adc_chn``CH``_filter_ctl_``K``_qs))          \
  end
  `CONFIG(0, 0)
  `CONFIG(0, 1)
  `CONFIG(0, 2)
  `CONFIG(0, 3)
  `CONFIG(0, 4)
  `CONFIG(0, 5)
  `CONFIG(0, 6)
  `CONFIG(0, 7)
  `CONFIG(1, 0)
  `CONFIG(1, 1)
  `CONFIG(1, 2)
  `CONFIG(1, 3)
  `CONFIG(1, 4)
  `CONFIG(1, 5)
  `CONFIG(1, 6)
  `CONFIG(1, 7)

  // --- End to end -------------------------------------------------------------------------------
  // A filter fires only if the voltage at the pin was in the window that software wrote (bits 11:2
  // to 27:18), or outside of it if bit 12 is set. The window is exact to one step of the ADC.
  for (genvar k = 0; k < 8; k++) begin : g_filter
    real lo0, hi0, lo1, hi1;
    assign lo0 = cfg0[k][11:2] * 2.3 / 1023.0;
    assign lo1 = cfg1[k][11:2] * 2.3 / 1023.0;
    assign hi0 = (cfg0[k][27:18] + 1) * 2.3 / 1023.0;
    assign hi1 = (cfg1[k][27:18] + 1) * 2.3 / 1023.0;
    a_window0: assert property (match[k] && !busy0[k] && cfg0[k][31] |->
        (v0 >= lo0 && v0 < hi0) == !cfg0[k][12]);
    a_window1: assert property (match[k] && !busy1[k] && cfg1[k][31] |->
        (v1 >= lo1 && v1 < hi1) == !cfg1[k][12]);
    a_enabled: assert property (match[k] && !busy0[k] && !busy1[k] |->
        cfg0[k][31] || cfg1[k][31]);
  end

  // A wake-up has a cause: a filter that fired, or the change to normal power mode.
  logic [7:0] fired;
  logic       mode_changed;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      fired <= '0; mode_changed <= 1'b0;
    end else begin
      fired <= fired | match; mode_changed <= mode_changed | dut.u_adc_ctrl_core.aon_fsm_trans;
    end
  end
  a_cause: assert property ((dut.reg2hw.filter_status.match.q & ~fired) == 0 &&
      (!dut.reg2hw.filter_status.trans.q || mode_changed) &&
      (!wkup || fired != 0 || mode_changed));

  // The check for corrupted write enables never reports an error by itself.
  a_no_we_error: assert property (!dut.u_reg.reg_we_err);

  // The block that answers the bus sees its signals unchanged, except for the check bits that the
  // register block adds to the responses. verify.tcl checks the bus protocol on this block.
  tlul_pkg::tl_d2h_t response;
  always_comb begin
    response = dut.u_reg.u_reg_if.tl_o;
    response.d_user = tl_o.d_user;
  end
  a_bus: assert property (dut.u_reg.u_reg_if.tl_i == tl_i && response == tl_o);

  // Must fail: a value needs a few cycles to cross to the clock of the controller.
  a_immediate: assert property (succeeded[0] |=> dut.u_reg.aon_adc_chn0_filter_ctl_0_qs == cfg0[0]);
  c_arrived:   cover property (dut.u_reg.aon_adc_chn0_filter_ctl_0_qs == 32'h87a00640 && !busy0[0]);
endmodule

bind adc_ctrl_system adc_ctrl_checks #(.MIN_POWERUP(MIN_POWERUP)) checks (.*);
