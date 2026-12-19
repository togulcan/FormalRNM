// SPDX-License-Identifier: MIT
// 3-bit Binary-Search SAR ADC proving exact 1-LSB quantization accuracy!
// Range: [0.0, 2.0) V, 8 codes, 1 LSB = 0.25 V.
module sar_step_logic (
    input  logic       clk,
    input  logic       rst_n,
    input  real        vin,
    output logic [2:0] code,
    output logic       done,
    output real        v_sample,
    output real        v_dac
);
  logic [1:0] step;
  logic [2:0] trial;
  real        v_trial;

  always_comb begin
    if (step == 2'd1)      trial = code | 3'b100;
    else if (step == 2'd2) trial = code | 3'b010;
    else if (step == 2'd3) trial = code | 3'b001;
    else                   trial = code;

    v_trial = $itor(trial) * 0.25;
    v_dac   = $itor(code) * 0.25;
  end

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      step     <= 2'd0;
      code     <= 3'd0;
      v_sample <= 0.0;
      done     <= 1'b0;
    end else if (!done) begin
      if (step == 2'd0) begin
        v_sample <= vin;
        code     <= 3'd0;
        step     <= 2'd1;
      end else begin
        if (v_sample >= v_trial)
          code <= trial;
        if (step == 2'd3)
          done <= 1'b1;
        else
          step <= step + 2'd1;
      end
    end
  end

`ifdef FORMAL
  always_comb begin
    assume (vin >= 0.0 && vin < 2.0);
  end

  // Expected HOLD: upon completion, SAR binary search achieves exact 1-LSB error [0, 0.25)
  p_sar_exact_1lsb: assert property (
      @(posedge clk) disable iff (!rst_n)
      done |-> (v_sample >= v_dac && v_sample < v_dac + 0.25)
  );

  // Expected HOLD: step 3 always completes conversion on the next cycle
  p_done_after_step3: assert property (
      @(posedge clk) disable iff (!rst_n)
      (step == 2'd3 && !done) |=> done
  );

  // Expected FAIL: 3-bit SAR cannot guarantee quantization error < 0.20 V (1 LSB is 0.25 V)
  p_sar_impossible_0v20: assert property (
      @(posedge clk) disable iff (!rst_n)
      done |-> (v_sample - v_dac < 0.20)
  );
`endif
endmodule
