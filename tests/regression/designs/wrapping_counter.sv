// SPDX-License-Identifier: MIT
// 4-bit unsigned counter exercising modular wrap-around at cycle 16.
module wrapping_counter (
    input  logic       clk,
    input  logic       rst_n,
    output logic [3:0] cnt,
    output logic       wrapped
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) begin
      cnt     <= 4'd0;
      wrapped <= 1'b0;
    end else begin
      cnt     <= cnt + 4'd1;
      wrapped <= (cnt == 4'd15);
    end
  end

`ifdef FORMAL
  // Expected HOLD: wrapped pulse implies cnt just wrapped back to 0
  p_wrapped_means_zero: assert property (
      @(posedge clk) disable iff (!rst_n)
      wrapped |-> (cnt == 4'd0)
  );

  // Expected HOLD at depth <= 16 (cycles 0..15: cnt goes 0..15, wrapped stays 0)
  // Expected FAIL at depth >= 17 (cycle 16: cnt wraps 15 -> 0 and wrapped == 1)
  p_never_wraps: assert property (
      @(posedge clk) disable iff (!rst_n)
      (!wrapped)
  );
`endif
endmodule
