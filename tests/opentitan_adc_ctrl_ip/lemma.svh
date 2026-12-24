// SPDX-License-Identifier: MIT
//
// A lemma is an assertion that other proofs may assume. Lemmas come in groups with the numbers 1,
// 2, 4, ... ASSUMED is the sum of the groups that are assumed; all other lemmas are assertions.
`ifndef ASSUMED
  `define ASSUMED 0
`endif
`define LEMMA(GROUP, NAME, EXPR)                                                 \
  if (`ASSUMED & GROUP) begin : g_``NAME always_comb NAME: assume (EXPR); end    \
  else                  begin : g_``NAME always_comb NAME: assert (EXPR); end
