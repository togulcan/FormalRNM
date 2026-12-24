# DragonPHY

`rtl/` holds unmodified files from [StanfordVLSI/dragonphy2](https://github.com/StanfordVLSI/dragonphy2), commit `996cc14f800b01c5ec0534e79dd2340f4de5e704`, directories `vlog/pack` and `vlog/chip_src/{flat_buffer,fir,dig_comp,mm_cdr}`. Copyright 2019 Stanford University, Apache License 2.0 (see `LICENSE`).

Our files:

- `receiver.sv` — sample buffer, equaliser, and comparators of 16 lanes. The channel adds interference from the previous bit (up to 40 % of the signal) and noise (up to 10 %).
- `clock_recovery.sv` — the clock recovery loop behind 16 ideal ADCs.
- `verify.tcl` — the expected verdicts.

DragonPHY's own analog models are driven by delays and events, which FormalRNM does not support. The channel and ADC here are simpler models of ours.
