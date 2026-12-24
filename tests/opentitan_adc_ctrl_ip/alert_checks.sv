// SPDX-License-Identifier: MIT
//
// The states that the decoder of a differential pair can reach.
`include "lemma.svh"

module diff_decode_checks #(parameter bit AsyncOn = 0) (input logic level_q);
  if (AsyncOn) begin : g_async
    wire [1:0] state = gen_async.state_q; // IsStd, IsSkewing, SigInt
    wire       valid = gen_async.diff_pq ^ gen_async.diff_nq;
    `LEMMA(1, l_state,
           state == 0 && valid && gen_async.skew_cnt_q == 0 && level_q == gen_async.diff_pq ||
           state == 1 && !valid && gen_async.skew_cnt_q == 1 ||
           state == 2 && !valid && gen_async.skew_cnt_q == 0)
  end
endmodule

bind prim_diff_decode diff_decode_checks #(.AsyncOn(AsyncOn)) checks (.*);
