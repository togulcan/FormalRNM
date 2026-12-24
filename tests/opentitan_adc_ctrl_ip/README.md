# Complete OpenTitan ADC controller

`rtl/` holds unmodified files from [lowRISC/opentitan](https://github.com/lowRISC/opentitan), commit `e73a27bade715c15bfb8e867dfc06d23c85257b4`: the top level and register block of the controller from `hw/ip/adc_ctrl/rtl`, and the parts they use from `hw/ip/prim/rtl`, `hw/ip/prim_generic/rtl`, `hw/ip/tlul/rtl`, and `hw/top_earlgrey/rtl`. Copyright lowRISC contributors, Apache License 2.0 (see `LICENSE` and `NOTICE`). The core of the controller comes from [`../opentitan_adc_ctrl`](../opentitan_adc_ctrl/), the ADC and the assertion macros from [`../opentitan_adc`](../opentitan_adc/).

`sva/` holds two unmodified files with assertions that OpenTitan adds in simulation: `adc_ctrl_fsm_sva_if.sv` from `hw/ip/adc_ctrl/dv/sva` and the bus protocol checker `tlul_assert.sv` from `hw/ip/tlul/rtl`. `verify.tcl` changes a few lines of them when it loads them, and says which and why.

`verify.tcl` proves the design in parts:

1. **Clock crossing of one register** (`cdc_block.sv`), with two clocks that have no fixed relation.
2. **Alert sender**, for all inputs.
3. **Bus protocol**, on the block that answers the bus, for all requests that the protocol allows.
4. **Complete controller** (`adc_ctrl_system.sv`) from the bus and the analog pins to the wake-up, with one clock. It first proves lemmas, for example that every clock crossing carries at most one request, and then assumes them in the proofs that need them (`lemma.svh`).

The checkers are `cdc_checks.sv`, `alert_checks.sv`, `bus_checks.sv`, `fsm_checks.sv`, and `checks.sv`, which also states the rules for software.

Not covered: the complete controller with two clocks, and OpenTitan's simulation checks of register accesses and of the power-up and wake-up times, which depend on its UVM testbench or on generated files. Two assertions of OpenTitan are not run on the complete controller; `verify.tcl` says why and what replaces them.
