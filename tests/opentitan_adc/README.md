# OpenTitan ADC

`rtl/` holds unmodified files from [lowRISC/opentitan](https://github.com/lowRISC/opentitan), commit `e73a27bade715c15bfb8e867dfc06d23c85257b4`: the ADC from `hw/top_earlgrey/ip/ast/rtl` and the assertion macros from `hw/ip/prim/rtl`. Copyright lowRISC contributors, Apache License 2.0 (see `LICENSE` and `NOTICE`).

Our files:

- `ast_pkg.sv` — replaces OpenTitan's package of the same name, which depends on the whole chip. The ADC uses one type of it.
- `checks.sv` — the bound checker, with the protocol that the ADC expects as assumptions.
- `verify.tcl` — the expected verdicts.
