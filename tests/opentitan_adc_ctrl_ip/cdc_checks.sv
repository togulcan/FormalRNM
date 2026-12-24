// SPDX-License-Identifier: MIT
//
// The clock crossing of a register: one request at a time travels through the request synchronizer
// to the slow clock, and through the acknowledge synchronizer back. The bits of `req` and `ack`
// say where it is. Meanwhile the source is busy. This holds for any relation of the clocks.
`include "lemma.svh"

module reqack_checks (input logic src_req_i);
  wire src_fsm = gen_nrz_hs_protocol.src_fsm_cs, dst_fsm = gen_nrz_hs_protocol.dst_fsm_cs;
  wire launched = gen_nrz_hs_protocol.src_req_q ^ src_fsm;
  wire [2:0] req = {gen_nrz_hs_protocol.src_req_q ^ gen_nrz_hs_protocol.req_sync.intq,
                    gen_nrz_hs_protocol.req_sync.intq ^ gen_nrz_hs_protocol.dst_req,
                    gen_nrz_hs_protocol.dst_req ^ dst_fsm};
  wire [2:0] ack = {gen_nrz_hs_protocol.dst_ack_q ^ gen_nrz_hs_protocol.ack_sync.intq,
                    gen_nrz_hs_protocol.ack_sync.intq ^ gen_nrz_hs_protocol.src_ack,
                    gen_nrz_hs_protocol.src_ack ^ src_fsm};
  wire ok = $countones({req, ack}) == launched && (!launched || src_req_i) &&
            gen_nrz_hs_protocol.dst_ack_q == dst_fsm;
endmodule

module cdc_checks #(parameter bit DstWrReq = 0) (input logic src_busy_q);
  wire [2:0] req = {u_src_to_dst_req.src_level ^ u_src_to_dst_req.prim_flop_2sync.intq,
                    u_src_to_dst_req.prim_flop_2sync.intq ^ u_src_to_dst_req.dst_level,
                    u_src_to_dst_req.dst_level ^ u_src_to_dst_req.dst_level_q};
  if (DstWrReq) begin : g_hw_writes
    // The hardware can update the register too. A software request may have to wait for that.
    wire waiting = u_arb.gen_wr_req.dst_req_q;
    wire active  = !u_arb.gen_wr_req.idle_q && u_arb.gen_wr_req.id_q == 0 &&
                   |u_arb.gen_wr_req.u_dst_update_sync.checks.req;
    `LEMMA(1, l_token, u_arb.gen_wr_req.u_dst_update_sync.checks.ok &&
           $countones(req) + waiting + active == src_busy_q &&
           !u_arb.gen_wr_req.idle_q == u_arb.gen_wr_req.u_dst_update_sync.checks.launched)
  end else begin : g_sw_only
    wire [2:0] ack = {u_arb.gen_passthru.u_dst_to_src_ack.src_level ^
                        u_arb.gen_passthru.u_dst_to_src_ack.prim_flop_2sync.intq,
                      u_arb.gen_passthru.u_dst_to_src_ack.prim_flop_2sync.intq ^
                        u_arb.gen_passthru.u_dst_to_src_ack.dst_level,
                      u_arb.gen_passthru.u_dst_to_src_ack.dst_level ^
                        u_arb.gen_passthru.u_dst_to_src_ack.dst_level_q};
    `LEMMA(1, l_token, $countones({req, ack}) == src_busy_q)
  end
endmodule

bind prim_sync_reqack reqack_checks checks (.*);
bind prim_reg_cdc cdc_checks #(.DstWrReq(DstWrReq)) checks (.*);
