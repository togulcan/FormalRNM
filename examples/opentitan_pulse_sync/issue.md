# [prim_pulse_sync] SrcPulseCheck_M does not fire when a second pulse comes too early

### Description

`SrcPulseCheck_M` in `prim_pulse_sync` is meant to fire if the source sends a pulse while the previous one is still on its way. Since 6241a0811493 (#16771) it misses this: two pulses in a row can both be lost without any assertion firing.

The flag has this reset:

```systemverilog
assign effective_rst_n = rst_src_ni && dst_pulse_o;
```

`dst_pulse_o` is low except during the destination pulse, so `src_active_flag_q` is held at 0 for the whole time that the pulse needs to cross. Before that commit, a pulse set the flag for one source cycle even while `dst_pulse_o` was low.

This affects only the check, not the synthesized logic. I have not found a block in OpenTitan that sends pulses too early. But #13893 describes this assertion as the way to find such blocks, and at the moment it can only catch a third or later pulse.

### How to reproduce

Save this as `repro.sv` in the root of the repository (tested at e73a27bade71):

```systemverilog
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
```

```console
$ verilator --binary --timing --assert -UVERILATOR -Wno-fatal --top tb +incdir+hw/ip/prim/rtl \
    hw/ip/prim_generic/rtl/prim_flop.sv hw/ip/prim_generic/rtl/prim_flop_2sync.sv \
    hw/ip/prim/rtl/prim_pulse_sync.sv repro.sv
$ ./obj_dir/Vtb
sent 2, received 0
```

`-UVERILATOR` makes `prim_assert.sv` use the standard macros, so the assertions are active. With `prim_pulse_sync.sv` from before 6241a0811493, `SrcPulseCheck_M` fires in this test.

### How it was found

I noticed this while verifying `adc_ctrl` with [FormalRNM](https://github.com/togulcan/FormalRNM), an open-source formal verification tool that I develop. For two unrelated clocks, FormalRNM

- proves that `src_active_flag_q` is never 1 while `dst_pulse_o` is 0,
- proves that `SrcPulseCheck_M` never fires on the second pulse after a reset, however early it comes,
- finds a trace in which two pulses are sent, none arrives, and `SrcPulseCheck_M` does not fire.

Simulation agrees, in Verilator 5.032 and Icarus Verilog 12. With a destination clock five times slower, I sent two pulses 1 to 20 source cycles apart, at all five clock phases. In 10 of these 100 runs at least one pulse was lost, and `SrcPulseCheck_M` fired in none of the 100.

### Possible fix

The source level differs from `dst_level_q` exactly until the end of the destination pulse, so the flag is not needed. This has to go below the declaration of `dst_level_q`:

```systemverilog
`ASSERT(SrcPulseCheck_M, src_pulse_i |-> src_level == dst_level_q, clk_src_i, !rst_src_ni)
```

This fires in the test above. If it holds, FormalRNM proves that at most one pulse is on its way at any time. It also holds for every `prim_pulse_sync` in `adc_ctrl`, which I checked with both clocks tied together.

It is stricter than the version before 6241a0811493, which only caught a pulse in the very next cycle. It may therefore fire in existing tests of other blocks; I have not run those.

I'm happy to open a pull request if this looks right to you.
