// SPDX-License-Identifier: MIT
//
// Two pulses in a row are lost, and no assertion of prim_pulse_sync fires.
`timescale 1ns / 1ps
module tb;
  logic clk_src = 0, clk_dst = 0, rst_n = 0, src_pulse = 0, dst_pulse;
  always #5  clk_src = !clk_src;                  // 100 MHz
  initial begin #3; forever #25 clk_dst = !clk_dst; end  // 20 MHz

  prim_pulse_sync dut (
    .clk_src_i(clk_src), .rst_src_ni(rst_n), .src_pulse_i(src_pulse),
    .clk_dst_i(clk_dst), .rst_dst_ni(rst_n), .dst_pulse_o(dst_pulse));

  int sent = 0, received = 0;
  always @(posedge clk_src) if (rst_n && src_pulse) sent++;
  always @(posedge clk_dst) if (rst_n && dst_pulse) received++;

  initial begin
    repeat (20) @(negedge clk_src); rst_n = 1;
    repeat (20) @(negedge clk_src); src_pulse = 1;
    repeat (2)  @(negedge clk_src); src_pulse = 0;  // two pulses in a row
    repeat (60) @(negedge clk_src);
    $display("sent %0d, received %0d", sent, received);
    $finish;
  end
endmodule
