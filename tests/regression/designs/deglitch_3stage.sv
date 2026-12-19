// SPDX-License-Identifier: MIT
// 3-stage mixed-signal deglitch pipeline requiring genuine k=3 induction, paired
// with an independent noisy channel to exercise COI pruning.
module deglitch_3stage (
    input  logic clk,
    input  logic rst_n,
    input  real  v_good,
    input  real  v_noisy,
    output logic stage2_ok,
    output logic noisy_trip
);
  logic v_ok;
  assign v_ok = (v_good >= 2.0);

  logic s0, s1, s2;
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      s0 <= 1'b1;
      s1 <= 1'b1;
      s2 <= 1'b1;
    end else begin
      s0 <= v_ok;
      s1 <= s0;
      s2 <= s1;
    end
  end
  assign stage2_ok = s2;

  // Independent noisy channel (outside COI of p_stage2_always_ok)
  logic       n_low;
  logic [2:0] noisy_sr;
  assign n_low = (v_noisy < 1.5);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      noisy_sr <= 3'b000;
    else
      noisy_sr <= {noisy_sr[1:0], n_low};
  end
  assign noisy_trip = (noisy_sr == 3'b111);

`ifdef FORMAL
  always_comb begin
    assume (v_good >= 2.2 && v_good <= 3.6);
    assume (v_noisy >= 0.0 && v_noisy <= 3.3);
  end

  // Expected PROVEN unboundedly at exact k=3 (fails k=0,1,2; closes at k=3!)
  p_stage2_always_ok: assert property (
      @(posedge clk) disable iff (!rst_n)
      stage2_ok
  );

  // Expected FAIL at cycle 3 (3 consecutive cycles of v_noisy < 1.5 fill noisy_sr)
  p_noisy_never_trips: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!noisy_trip)
  );
`endif
endmodule
