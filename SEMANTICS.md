# FormalRNM Semantic Contract

This document defines the exact formal execution model, abstractions, and boundaries of **FormalRNM**. Any SystemVerilog construct outside this contract is rejected with a `ConvertError` rather than silently mis-modeled as an unconstrained signal.

---

## 1. Execution Model: Single-Clock Synchronous Step

FormalRNM models a design as a discrete-time **single-clock synchronous transition system** over ticks $t = 0, 1, 2, \dots$:

- **Single `posedge` clock:** Every `always_ff` / clocked `always` block and every concurrent SVA assertion (`assert`/`assume`/`cover property`) must reference the **same single `posedge` clock signal** (resolved through pass-through port/wire aliases across module hierarchy).
- **Combinational semantics:** `assign`, `always_comb`, `always @*`, user-defined `nettype` resolvers (`with resolve_fn`), and `wand`/`wor` nets evaluate instantaneously within each cycle $t$ and must form an acyclic DAG (combinational loops are rejected by `IrValidator`).
- **Sequential semantics:** Non-blocking assignments (`<=`) inside `always_ff @(posedge clk ...)` define the next-state relation $s_{t+1} = f(s_t, x_t)$. Registers not assigned on a path hold their previous value.
- **No continuous time or event queue:** `#delay` timing controls, intra-assignment delays (`q <= #1 d`), `$realtime`/`$time`, `always_latch`, level-sensitive `always @(sig)` blocks, `negedge` clocks, gated clocks (`iff`), and multi-clock designs are **rejected with `ConvertError`**.

---

## 2. Two-State Logic Semantics (No `X` / `Z`)

- All integral signals (`logic`, `bit`, packed structs/arrays) are encoded as **2-state SMT bit-vectors** (`0`/`1` only). Four-state `X`/`Z` propagation is not modeled.
- **Bit-vector division/modulo by zero** follows SMT-LIB `QF_BV` total semantics (`bvudiv(x, 0) = '1`, `bvsdiv(x, 0) = ±1`), whereas SystemVerilog simulation produces `X`. Guard divisors with assertions or assumptions when verifying dividers.
- **High-impedance analog drivers** in user-defined `EEnet` nettypes are modeled explicitly via sentinel fields (e.g. `R == 0.0` in a Thevenin resolver) rather than 4-state `Z`.

---

## 3. Real Numbers: Mathematical Rationals vs. IEEE-754 `double`

- SystemVerilog `real` signals are encoded as **exact mathematical reals** (`Real` sort in Z3, solved via `QF_LRA` for linear expressions).
- **Important abstraction difference from simulation:** In IEEE 1800 simulation, `real` is IEEE-754 binary64 (`double`), where `0.1 + 0.2 != 0.3`. In FormalRNM's rational model, `0.1 + 0.2 == 0.3` holds exactly and dense rational counterexamples (e.g. `493/200`) have infinite precision.
  - Design specifications should use explicit tolerances/margins when comparing against simulation or silicon measurements.
- **Linear vs. nonlinear arithmetic:**
  - Linear real arithmetic (`+`, `-`, `*` or `/` by constants, plus constant-resistance `EEnet` dividers linearized over identical driver enables) stays in decidable `QF_LRA`.
  - Multiplying or dividing **two symbolic `real` signals** enters nonlinear real arithmetic (`QF_NRA`), which is incomplete and may return `CheckStatus::Unknown` or run slowly.
- **Mixed-domain conversions:**
  - `$itor(bv)` converts signed/unsigned bit-vectors to exact mathematical reals.
  - `$rtoi(r)` truncates **toward zero** (e.g. `$rtoi(-2.9) == -2`, not floor `-3`).
  - Implicit `real` → integral assignment rounds **half away from zero** per IEEE 1800 §6.12.2 (e.g. `2.5 -> 3`, `-2.5 -> -3`), modulo $2^w$.

---

## 4. Initial State & Reset Semantics

FormalRNM **never guesses reset signals by name** (signals named `first`, `burst`, or `worst` are never mistaken for resets). Reset initialization follows three clear, structural rules:

- **Default — structural async-reset auto-inference (`auto_async_reset = true`):**
  - Unambiguous asynchronous reset blocks — `always_ff @(posedge clk or negedge R)` with a matching top-level `if (!R)` / `if (R == 1'b0)`, or `always_ff @(posedge clk or posedge R)` with `if (R)` / `if (R == 1'b1)` (in either sensitivity-list order, regardless of what `R` is named) — automatically populate `State::init` at cycle $t = 0$.
  - Registers inside **synchronous-only** blocks (`always_ff @(posedge clk)`) without an explicit `initial` block or variable declaration initializer start **completely unconstrained** at $t = 0$.
  - Note: Asynchronous resets are modeled synchronously at tick boundaries (`R` sampled at tick $t$ takes effect at tick $t+1$).
- **Explicit reset override (required for synchronous resets):**
  - **CLI:** `--reset rst --reset-active-high` (or `--reset rst_n --reset-active-low`)
  - **Tcl:** `set_reset rst -active_high` / `set_reset rst_n -active_low` / `clear_reset`
  - **TOML:** `reset = "rst"` and `reset_active_low = false` under `[design]`
  - **Python:** `session.set_reset("rst", active_low=False)` / `session.clear_reset()`
  - When configured, `State::init` is extracted exclusively from branches matching that canonical signal (resolved across hierarchy port aliases) and polarity, for both synchronous and asynchronous `always_ff` blocks.
- **Disabling reset inference (power-up / uninitialized checks):**
  - Pass `--no-reset` (CLI), `set_reset -none` (Tcl), `reset = "none"` or `auto_async_reset = false` (TOML), or `session.disable_reset()` (Python) to leave every register without an `initial` block completely unconstrained at $t = 0$.

---

## 5. Strictly Rejected Constructs & IR Validation

To guarantee no construct silently degrades into a free unconstrained signal, FormalRNM throws `ConvertError` on:

| Construct | Behavior |
| :--- | :--- |
| `always_latch` | Rejected (`ConvertError`) |
| Level-sensitive `always @(vin)` / `always @(a or b)` | Rejected (`ConvertError`; use `always_comb` or `always @*`) |
| Blocking `=` to a module-level signal inside `always_ff` | Rejected (`ConvertError`; local loop/block variables are allowed) |
| Non-blocking `<=` inside `always_comb` or `initial` | Rejected (`ConvertError`) |
| `#delay`, intra-assignment `<= #1`, `@event` inside a block | Rejected (`ConvertError`) |
| `negedge` clock, gated clock (`iff`), or multiple distinct clocks | Rejected (`ConvertError`) |
| Multiple drivers on a `State`, `Wire`, or unresolved `net` | Rejected (`ConvertError`; use `wand`/`wor` or `nettype ... with`) |
| Combinational loops (including incomplete partial-bit writes in `always_comb`) | Rejected by `IrValidator` (`ConvertError`) |
| COI witness lifting failure | Never fabricates zeros; marks pruned signals `?` (table) / `x` (VCD) and emits `[WARN]` |
