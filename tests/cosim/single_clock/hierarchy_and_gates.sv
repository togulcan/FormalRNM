// SPDX-License-Identifier: MIT
// Arrays of instances (ascending, descending, offset, nested in generate blocks), gate
// primitives, and bits of one vector driven from different places.
module hg_cell #(parameter int INC = 1) (
    input  logic       clk,
    input  logic       rst_n,
    input  logic [2:0] d,
    input  logic       en,
    output logic [2:0] q,
    output wire        par
);
  xor g_par (par, q[0], q[1], q[2]);
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) q <= 3'd0;
    else if (en) q <= q + d + 3'(INC);
endmodule

module hierarchy_and_gates (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [11:0] d,
    input  logic [3:0]  en,
    output wire  [11:0] q_desc,
    output wire  [3:0]  par_desc,
    output wire  [11:0] q_asc,
    output wire  [3:0]  par_asc,
    output wire  [5:0]  q_gen,
    output wire  [1:0]  par_gen,
    output wire  [7:0]  gates,
    output wire  [3:0]  buffers,
    output wire  [3:0]  bank
);
  // Each instance gets its slice of `d`, the leftmost instance the leftmost slice.
  hg_cell u_desc[3:0] (.clk, .rst_n, .d(d), .en(en), .q(q_desc), .par(par_desc));
  hg_cell #(.INC(3)) u_asc[4:7] (.clk(clk), .rst_n(rst_n), .d(d), .en(en), .q(q_asc),
                                 .par(par_asc));

  for (genvar i = 1; i < 3; i++) begin : g
    hg_cell #(.INC(i)) u (.clk, .rst_n, .d(d[3*i+:3]), .en(en[i]), .q(q_gen[3*(i-1)+:3]),
                          .par(par_gen[i-1]));
  end

  and  (gates[0], d[0], d[1], d[2]);
  nand (gates[1], d[0], d[1], d[2]);
  or   (gates[2], d[3], d[4], d[5]);
  nor  (gates[3], d[3], d[4], d[5]);
  xor  (gates[4], d[6], d[7], d[8]);
  xnor (gates[5], d[6], d[7], d[8]);
  assign gates[7:6] = {en[0], ~en[1]};
  buf (buffers[0], buffers[1], d[9]);
  not (buffers[2], buffers[3], d[10]);
  and u_bank[3:0] (bank, d[3:0], en);
endmodule
