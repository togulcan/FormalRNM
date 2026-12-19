// Toolchain smoke test: exercises every SV-RNM feature FormalRNM's frontend
// must accept. Only meaningful when compiled with -DFORMAL.
module smoke (
    input  logic       clk,
    input  logic       rst_n,
    input  real        vin,
    input  logic [3:0] code,
    output real        vout,
    output logic       hi
);
  real  scaled;
  logic hi_q;

  always_comb begin
    scaled = $itor(code) * 0.1 + vin;
    vout   = scaled;
    hi     = scaled > 1.0;
  end

  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) hi_q <= 1'b0;
    else        hi_q <= hi;
  end

`ifdef FORMAL
  always_comb begin
    assume (vin >= 0.0 && vin <= 1.8);
  end

  p_hi_means_big: assert property (@(posedge clk) disable iff (!rst_n)
      hi |-> (scaled > 1.0));
`endif
endmodule
