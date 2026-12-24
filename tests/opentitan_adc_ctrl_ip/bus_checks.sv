// SPDX-License-Identifier: MIT
//
// Runs OpenTitan's bus protocol checker on the block that answers the bus, with a lemma for it.
`include "lemma.svh"

bind tlul_adapter_reg tlul_assert #(.EndpointType("Device")) protocol (
    .clk_i, .rst_ni, .h2d(tl_i), .d2h(tl_o));

module bus_lemmas
  import tlul_pkg::*;
(
    input logic       outstanding_q, // a request waits for its response:
    input logic [7:0] reqid_q,       // its source,
    input logic [1:0] reqsz_q,       // its size,
    input tl_d_op_e   rspop_q        // and the kind of response
);
  // The checker keeps a table of pending requests with one entry for each of the 256 sources. Only
  // the request that the block is about to answer is in it.
  for (genvar i = 0; i < 256; i++) begin : g_source
    wire pending = outstanding_q && reqid_q == i;
    `LEMMA(1, l_pending, protocol.pend_req[i].pend == pending && (!pending ||
           protocol.pend_req[i].size == reqsz_q &&
           rspop_q == (protocol.pend_req[i].opcode == Get ? AccessAckData : AccessAck)))
  end
endmodule

bind tlul_adapter_reg bus_lemmas lemmas (.*);
