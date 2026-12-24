// SPDX-License-Identifier: MIT
// Indices that are signals: bit and part selects, unpacked arrays, a register file, reals, and
// writes whose index is outside the array.
module dynamic_select_and_memory (
    input  logic              clk,
    input  logic              rst_n,
    input  logic        [2:0] ra,
    input  logic        [2:0] wa,
    input  logic              we,
    input  logic        [7:0] d,
    input  real               vin,
    output logic              bit_sel,
    output logic        [3:0] part_up,
    output logic        [3:0] part_down,
    output logic        [7:0] rdata,
    output logic        [7:0] onehot,
    output logic        [7:0] patched,
    output real               vtap,
    output logic        [3:0] nib,
    output logic        [7:0] small_sum
);
  logic [7:0] mem[8];
  logic [7:0] small_mem[0:4];
  logic [3:0] nibs[1:0];
  real        taps[0:7];
  wire  [11:0] wide;

  assign bit_sel   = d[ra];
  assign wide      = {4'b0, d};
  assign part_up   = wide[ra+:4];
  assign part_down = wide[{1'b0, wa}+4'd3-:4];
  assign rdata     = mem[ra];
  assign vtap      = taps[wa];
  assign nib       = nibs[ra[0]];

  always_comb begin
    onehot     = 8'd0;
    onehot[wa] = we;
    patched    = d;
    patched[wa[1:0]+:2] = 2'b10;
    patched[ra] = ~patched[ra];
  end

  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin
      for (int i = 0; i < 8; i++) begin
        mem[i]  <= 8'(i * 3);
        taps[i] <= 0.125 * i;
      end
      for (int i = 0; i < 5; i++) small_mem[i] <= 8'(i);
      nibs[0] <= 4'd1;
      nibs[1] <= 4'd2;
    end else begin
      if (we) mem[wa] <= mem[ra] + d;
      taps[wa] <= taps[ra] * 0.5 + vin;
      small_mem[wa] <= d;  // writes to 5..7 have no effect
      nibs[wa[1]][ra[1:0]] <= d[7];
    end

  assign small_sum = small_mem[0] + small_mem[1] + small_mem[2] + small_mem[3] + small_mem[4];
endmodule
