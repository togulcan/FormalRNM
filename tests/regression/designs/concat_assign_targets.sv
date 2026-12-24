// SPDX-License-Identifier: MIT
// Concatenations as assignment targets: blocking order, compound operators, array elements in
// unrolled loops, and packed struct members. `p_carry_lost_fail` is a canary.
module concat_assign_targets (
    input logic [7:0] x,
    input logic [7:0] y
);
  typedef struct packed {
    logic [2:0] f;
    logic       g;
  } fields_t;

  logic       carry;
  logic [7:0] sum;
  logic [3:0] a, b, q;
  logic [3:0] arr [0:2];
  fields_t    p;

  assign {carry, sum} = x + y;

  always_comb begin
    {a, b} = x;
    {a, b} = {b, a};
    {a, b} += 8'd1;
    {a, b}++;
    for (int i = 0; i < 3; i++) arr[i] = 4'd0;
    for (int i = 0; i < 2; i++) {arr[i+1], arr[0]} = {x[3:0], x[7:4]};
    {q, p.f, p.g} = {x[0], x[7:1]};
`ifdef FORMAL
    p_carry: assert (carry == (9'(x) + 9'(y) > 9'd255) && sum == x + y);
    p_blocking: assert ({a, b} == {x[3:0], x[7:4]} + 8'd2);
    p_array: assert (arr[1] == x[3:0] && arr[2] == x[3:0] && arr[0] == x[7:4]);
    p_struct: assert (q == {x[0], x[7:5]} && p == x[4:1]);
    p_carry_lost_fail: assert (!carry);
`endif
  end
endmodule
