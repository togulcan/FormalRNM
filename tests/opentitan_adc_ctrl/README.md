# OpenTitan ADC controller

`rtl/` holds unmodified files from [lowRISC/opentitan](https://github.com/lowRISC/opentitan), commit `e73a27bade715c15bfb8e867dfc06d23c85257b4`: the controller from `hw/ip/adc_ctrl/rtl` and the parts it uses from `hw/ip/prim/rtl` and `hw/ip/prim_generic/rtl`. Copyright lowRISC contributors, Apache License 2.0 (see `LICENSE` and `NOTICE`). The ADC and the assertion macros come from [`../opentitan_adc`](../opentitan_adc/).

Our files:

- `adc_system.sv` — connects the controller to the ADC. The registers are inputs; OpenTitan's register block is not included. Both clocks of the controller are the same clock here.
- `checks.sv` — the bound checker, from the analog pins to the filters.
- `verify.tcl` — the expected verdicts.

Some properties cannot be proven directly, because k-induction starts from states that the design never reaches. `verify.tcl` therefore works in two steps: it proves four lemmas, then assumes them to prove everything else.
