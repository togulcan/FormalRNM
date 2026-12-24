// SPDX-License-Identifier: MIT
//
// Sends two pulses, `gap` source cycles apart, to a destination clock that is five times slower,
// for all five positions of the first pulse relative to the destination clock.
`timescale 1ns / 1ps
module tb;
  logic clk_src = 0, clk_dst = 0, rst_n = 0, src_pulse = 0;
  logic dst_pulse, fires_now, fires_before, fires_level;
  always #5 clk_src = !clk_src;
  initial begin
    #3;
    forever #25 clk_dst = !clk_dst;
  end
  pulse_sync_checks u (.*);

  int received, n_now, n_before, n_level;
  always @(posedge clk_dst) if (rst_n && dst_pulse) received <= received + 1;
  always @(posedge clk_src) if (rst_n) begin
    if (fires_now) n_now <= n_now + 1;
    if (fires_before) n_before <= n_before + 1;
    if (fires_level) n_level <= n_level + 1;
  end

  int lost, runs_now, runs_before, runs_level;
  initial begin
    $display("Runs out of 5 with a lost pulse, and in which each check fires");
    $display("gap  lost  now  before  level");
    for (int gap = 1; gap <= 20; gap++) begin
      lost = 0; runs_now = 0; runs_before = 0; runs_level = 0;
      for (int phase = 0; phase < 5; phase++) begin
        rst_n = 0;
        repeat (20) @(negedge clk_src);
        received = 0; n_now = 0; n_before = 0; n_level = 0;
        rst_n = 1;
        repeat (20 + phase) @(negedge clk_src);
        src_pulse = 1;
        @(negedge clk_src);
        for (int i = 1; i < gap; i++) begin
          src_pulse = 0;
          @(negedge clk_src);
        end
        src_pulse = 1;
        @(negedge clk_src);
        src_pulse = 0;
        repeat (41 - (gap + phase) % 5) @(negedge clk_src);
        if (received < 2) lost++;
        if (n_now > 0) runs_now++;
        if (n_before > 0) runs_before++;
        if (n_level > 0) runs_level++;
      end
      $display("%3d  %4d  %3d  %6d  %5d", gap, lost, runs_now, runs_before, runs_level);
    end
    $finish;
  end
endmodule
