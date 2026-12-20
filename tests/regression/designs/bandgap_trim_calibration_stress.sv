// SPDX-License-Identifier: MIT
// Mixed-signal stress benchmark: Bandgap Voltage Reference with 5-bit signed
// binary-search digital trim calibration FSM and PTAT/CTAT temperature drift.
// Exercises signed-to-real ($itor on signed BV), multi-cycle binary search FSM,
// dense rational temperature counterexamples, and SVA ##5 convergence checks.
module bandgap_trim_calibration_stress #(
    parameter real V_TARGET    = 1.200,
    parameter real V_TRIM_STEP = 0.010,  // 10 mV per LSB; signed 5-bit [-16..+15] -> [-160mV..+150mV]
    parameter real TC_SLOPE    = 0.0004, // +0.4 mV/degC residual PTAT drift around 25 C
    parameter real V_OFFSET_MAX = 0.080  // +/- 80 mV process offset
) (
    input  logic              clk,
    input  logic              rst_n,
    input  logic              start_cal,
    input  real               temp_c,       // Temperature in [-40, +125] degC
    input  real               proc_offset,  // Process offset in [-80 mV, +80 mV]
    output logic signed [4:0] trim_code,    // Signed 5-bit trim [-16..+15]
    output logic [2:0]        cal_step,     // 0=IDLE, 1..5=SAR bit trials, 6=DONE
    output logic              cal_done,
    output real               v_bg
);
  // Analog bandgap output voltage: nominal + process offset + temp drift + signed trim DAC.
  assign v_bg = V_TARGET + proc_offset + TC_SLOPE * (temp_c - 25.0) +
                $itor(trim_code) * V_TRIM_STEP;

  // Comparator: 1 when bandgap output is below target (need higher trim_code).
  logic bg_low;
  assign bg_low = (v_bg < V_TARGET);

  // Latched environmental corner held steady during a calibration sweep.
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      trim_code <= 5'sd0;
      cal_step  <= 3'd0;
      cal_done  <= 1'b0;
    end else begin
      case (cal_step)
        3'd0: begin
          cal_done <= 1'b0;
          if (start_cal) begin
            trim_code <= 5'sd0;
            cal_step  <= 3'd1;
          end
        end
        // Binary search adjustments: +/-8, +/-4, +/-2, +/-1, +/-1 (5 cycles).
        3'd1: begin
          trim_code <= bg_low ? (trim_code + 5'sd8) : (trim_code - 5'sd8);
          cal_step  <= 3'd2;
        end
        3'd2: begin
          trim_code <= bg_low ? (trim_code + 5'sd4) : (trim_code - 5'sd4);
          cal_step  <= 3'd3;
        end
        3'd3: begin
          trim_code <= bg_low ? (trim_code + 5'sd2) : (trim_code - 5'sd2);
          cal_step  <= 3'd4;
        end
        3'd4: begin
          trim_code <= bg_low ? (trim_code + 5'sd1) : (trim_code - 5'sd1);
          cal_step  <= 3'd5;
        end
        3'd5: begin
          // Final 1-LSB clamp check (never wraps signed 5-bit [-16..+15]).
          if (bg_low && trim_code < 5'sd15)
            trim_code <= trim_code + 5'sd1;
          else if (!bg_low && trim_code > -5'sd16)
            trim_code <= trim_code - 5'sd1;
          cal_step <= 3'd6;
          cal_done <= 1'b1;
        end
        default: begin
          cal_step <= 3'd6;
          cal_done <= 1'b1;
        end
      endcase
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (temp_c >= -40.0 && temp_c <= 125.0);
    assume (proc_offset >= -V_OFFSET_MAX && proc_offset <= V_OFFSET_MAX);
  end

  // Hold temperature and process offset constant during calibration steps.
  a_env_stable_during_cal: assume property (
      @(posedge clk) disable iff (!rst_n)
      (cal_step != 3'd0) |-> ($stable(temp_c) && $stable(proc_offset))
  );

  // 1. Calibration FSM never enters illegal state 7 (PROVEN via simple-path / 1-inductive).
  p_cal_step_valid: assert property (
      @(posedge clk) disable iff (!rst_n)
      cal_step <= 3'd6
  );

  // 2. `cal_done` asserts strictly in state 6 (PROVEN).
  p_done_iff_step6: assert property (
      @(posedge clk) disable iff (!rst_n)
      cal_done == (cal_step == 3'd6)
  );

  // 3. Starting calibration from IDLE guarantees `cal_done` exactly 6 cycles later!
  p_cal_completes_in_6: assert property (
      @(posedge clk) disable iff (!rst_n)
      (cal_step == 3'd0 && start_cal) |-> ##6 cal_done
  );

  // 4. After calibration completes, bandgap voltage is within +/- 2 LSB (+/- 20 mV) of 1.200 V!
  p_cal_accuracy_20mv: assert property (
      @(posedge clk) disable iff (!rst_n)
      cal_done |-> (v_bg >= (V_TARGET - 0.020) && v_bg <= (V_TARGET + 0.020))
  );

  // 5. Intentional overly-tight spec (+/- 2 mV < 1 LSB = 10 mV): MUST FAIL with a dense
  //    rational counterexample after calibration finishes!
  p_false_sub_lsb_2mv: assert property (
      @(posedge clk) disable iff (!rst_n)
      cal_done |-> (v_bg >= (V_TARGET - 0.002) && v_bg <= (V_TARGET + 0.002))
  );

  // 6. Reachable covers: positive trim corner, negative trim corner, and full calibration done.
  c_cal_done_pos_trim: cover property (
      @(posedge clk) disable iff (!rst_n)
      cal_done && (trim_code >= 5'sd8)
  );
  c_cal_done_neg_trim: cover property (
      @(posedge clk) disable iff (!rst_n)
      cal_done && (trim_code <= -5'sd8)
  );

  // 7. Unreachable cover: state 7 is never reached.
  c_step7_unreach: cover property (
      @(posedge clk) disable iff (!rst_n)
      cal_step == 3'd7
  );
`endif
endmodule
