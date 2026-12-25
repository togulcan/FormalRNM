# A gap in OpenTitan's `SrcPulseCheck_M`

`prim_pulse_sync` passes a pulse from one clock to another. If the source sends a second pulse before the first has arrived, both can be lost. The assertion `SrcPulseCheck_M` should report this, but since commit [`6241a0811493`](https://github.com/lowRISC/opentitan/commit/6241a0811493) its flag is held in reset while `dst_pulse_o` is low.

| Check | Result |
|---|---|
| The flag is set only during the destination pulse | proven |
| `SrcPulseCheck_M` never fires on the second pulse after a reset | proven |
| Two pulses are lost and `SrcPulseCheck_M` stays silent | reachable, trace of 5 ticks |
| With `src_pulse_i \|-> src_level == dst_level_q` as the rule, at most one pulse is on its way | proven |

All results hold for two unrelated clocks.

- `verify.tcl`: these checks. Run `formalrnm examples/opentitan_pulse_sync/verify.tcl`.
- `repro.sv`: the shortest simulation, with nothing but OpenTitan's files.
- `tb.sv`: a simulation of two pulses at distances from 1 to 20 cycles. It compares the assertion of today, the one before the commit, and the replacement (`pulse_sync_checks.sv`).

The gap is reported to OpenTitan as [issue 33560](https://github.com/lowRISC/opentitan/issues/33560).
