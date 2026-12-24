// SPDX-License-Identifier: MIT
//
// Receiver built from DragonPHY's equaliser (comb_ffe), sample buffer and comparators. The channel
// and the time-interleaved ADC in front of them are real-valued models.
module receiver #(
    parameter int  N     = 16,   // interleaved lanes
    parameter int  TAPS  = 10,   // equaliser taps per lane
    parameter real ISI   = 0.4,  // largest intersymbol interference
    parameter real NOISE = 0.1   // largest noise amplitude
) (
    input logic clk,
    input logic rstb,
    input logic tx [N-1:0],      // transmitted bits
    input real  isi,             // share of the previous bit that arrives with each bit
    input real  noise [N-1:0]
);
  real               rx   [N-1:0];
  logic signed [7:0] code [N-1:0];
  logic signed [7:0] pipe [N-1:0][1:0];
  logic signed [7:0] flat [2*N-1:0];
  logic signed [9:0] weight [TAPS-1:0][N-1:0];
  logic              disabled [TAPS-1:0][N-1:0];
  logic [4:0]        shift [N-1:0];
  logic signed [9:0] equalised [N-1:0];
  logic signed [9:0] threshold [N-1:0];
  logic              rx_bit [N-1:0];
  logic [9:0]        confidence [N-1:0];
  logic              last;       // last bit of the previous cycle

  always_ff @(posedge clk or negedge rstb)
    if (!rstb) last <= 1'b0;
    else       last <= tx[N-1];

  for (genvar i = 0; i < N; i++) begin : lane
    if (i == 0) assign rx[i] = (tx[i] ? 1.0 : -1.0) + (last    ? isi : -isi) + noise[i];
    else        assign rx[i] = (tx[i] ? 1.0 : -1.0) + (tx[i-1] ? isi : -isi) + noise[i];
    assign code[i]      = $rtoi(rx[i] * 64.0);
    assign shift[i]     = 5'd6;
    assign threshold[i] = '0;
    for (genvar t = 0; t < TAPS; t++) begin : tap
      assign weight[t][i]   = t == 0 ? 10'sd64 : t == 1 ? -10'sd16 : 10'sd0;
      assign disabled[t][i] = 1'b0;
    end
  end

  signed_buffer #(.numChannels(N), .bitwidth(8), .depth(1)) buffer_i (
      .in(code), .clk, .rstb, .buffer(pipe));
  signed_flatten_buffer #(.numChannels(N), .bitwidth(8), .depth(1)) flatten_i (
      .buffer(pipe), .flat_buffer(flat));
  comb_ffe #(.codeBitwidth(8), .weightBitwidth(10), .resultBitwidth(10), .ffeDepth(TAPS),
             .numChannels(N), .numBuffers(2), .t0_buff(1)) ffe_i (
      .weights(weight), .flat_codes(flat), .shift_index(shift), .disable_product(disabled),
      .estimated_bits(equalised));
  comb_comp #(.numChannels(N), .inputBitwidth(10), .confidenceBitwidth(10),
              .thresholdBitwidth(10)) comparator_i (
      .codes(equalised), .thresh(threshold), .clk, .rstb, .bit_out(rx_bit), .confidence);
endmodule

module receiver_checks #(parameter int N = 16, parameter real ISI = 0.4, NOISE = 0.1) (
    input logic clk, rstb,
    input logic tx [N-1:0], rx_bit [N-1:0],
    input real  isi, noise [N-1:0]
);
  default clocking @(posedge clk); endclocking
  default disable iff (!rstb);

  // The buffer holds a complete previous sample from the second cycle on.
  logic primed;
  always_ff @(posedge clk or negedge rstb)
    if (!rstb) primed <= 1'b0;
    else       primed <= 1'b1;

  always_comb m_isi: assume (isi >= 0.0 && isi <= ISI);
  for (genvar i = 0; i < N; i++) begin : lane
    always_comb m_noise: assume (noise[i] >= -NOISE && noise[i] <= NOISE);
    a_bit: assert property (primed |-> rx_bit[i] == tx[i]);
  end
endmodule

bind receiver receiver_checks #(.N(N), .ISI(ISI), .NOISE(NOISE)) checks (.*);
