// SPDX-License-Identifier: MIT
// Function inlining, `=` vs `<=` ordering in clocked blocks, and initial values from
// declarations, `initial` blocks, and asynchronous and synchronous resets.
module functions_and_assign_order (
    input  logic              clk,
    input  logic              rst_n,
    input  logic              clr,
    input  logic        [7:0] d,
    input  logic signed [5:0] s,
    input  real               vin,
    output logic        [3:0] ones,
    output logic        [2:0] lead,
    output real               vclip,
    output logic        [7:0] stage1,
    output logic        [7:0] stage2,
    output logic        [7:0] swap_a,
    output logic        [7:0] swap_b,
    output logic        [7:0] mixed,
    output logic        [7:0] n_sync,
    output logic        [7:0] n_decl,
    output real               vacc
);
  function automatic logic [3:0] count_ones(input logic [7:0] x);
    logic [3:0] n;
    n = 4'd0;
    for (int i = 0; i < 8; i++) if (x[i]) n = n + 4'd1;
    count_ones = n;
  endfunction

  function automatic logic [2:0] highest(input logic [7:0] x);
    highest = 3'd0;
    for (int i = 0; i < 8; i++) if (x[i]) highest = i[2:0];
  endfunction

  // Truncates and re-extends its argument, and calls another function.
  function automatic logic signed [7:0] scale(input logic signed [3:0] x, input logic neg);
    logic signed [7:0] t;
    t = x * 3;
    if (neg) t = -t;
    scale = t + $signed({1'b0, count_ones(8'(x))});
  endfunction

  function automatic real clip(input real v, input real lo, input real hi);
    real r;
    r = v;
    if (r < lo) r = lo;
    else if (r > hi) r = hi;
    clip = r;
  endfunction

  assign ones  = count_ones(d);
  assign lead  = highest(d);
  assign vclip = clip(vin, 0.25, 2.5) - clip(-vin, -1.0, 0.5);

  // Blocking temporary read by a later non-blocking assignment; stage2 sees the old stage1.
  logic [7:0] tmp;
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) begin
      stage1 <= 8'hA5;
      stage2 <= 8'h3C;
      swap_a <= 8'd1;
      swap_b <= 8'd2;
    end else begin
      stage1 <= d + 8'd1;
      stage2 <= stage1;
      swap_a <= swap_b ^ d;
      swap_b <= swap_a;
    end

  // `tmp` changes immediately; the last assignment to `mixed` in program order wins.
  always @(posedge clk) begin
    tmp = d ^ 8'h0F;
    tmp = tmp + scale(s[3:0], s[5]);
    mixed <= tmp;
    if (d[0]) mixed <= tmp - {2'b00, s};
    tmp = 8'd0;
    if (clr) mixed[3:0] <= tmp[3:0];
  end

  initial n_sync = 8'd7;
  always_ff @(posedge clk)
    if (clr) n_sync <= 8'd100;
    else n_sync <= n_sync + {4'd0, ones};

  logic [7:0] n_decl_i = 8'd200;
  always_ff @(posedge clk) n_decl_i <= n_decl_i + 8'd9;
  assign n_decl = n_decl_i;

  initial vacc = 0.5;
  always_ff @(posedge clk) vacc <= clip(vacc + 0.25 * vin, -1.0, 3.0);
endmodule
