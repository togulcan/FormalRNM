# FormalRNM Semantics & Design Choices

This document describes the exact formal semantics implemented by FormalRNM's SystemVerilog-to-IR frontend and Z3 prover, together with deliberate modelling abstractions and known limitations.

## 1. Real Arithmetic: Exact Rationals (Not IEEE-754 Doubles)

- `real` signals and constants are encoded as **exact mathematical rationals** in Z3 (`Real` sort), not IEEE-754 binary64 floating-point numbers.
- Exact decimal identities such as `0.1 + 0.2 == 0.3` and `(1.0 / 3.0) * 3.0 == 1.0` hold in FormalRNM, whereas binary floating-point simulators incur rounding error.
- **Implication for simulation correlation:** Near exact comparator thresholds, FormalRNM can disagree with a double-precision simulator, and a counterexample witness containing exact rational values (e.g., `121/50` or a point infinitesimally close to a boundary) may not reproduce identically in IEEE-754 simulation.
- Implicit `real -> int` conversion rounds half away from zero, and `$rtoi` truncates toward zero (matching IEEE 1800), encoded with linear integer constraints.

## 2. Decidability: Linear vs. Nonlinear Real Arithmetic

- FormalRNM's `QF_BV` + `QF_LRA` decidability applies when real multiplications and divisions use **constant coefficients** (linear real arithmetic, including constant-conductance EEnet resolution).
- Multiplying or dividing two symbolic `real` signals produces **nonlinear real arithmetic** (`QF_NRA`), and combining nonlinear reals with bit-vector↔real domain bridges (`$itor`, `$rtoi`, implicit rounding) introduces nonlinear integer-real arithmetic (`QF_NIRA`).
- On nonlinear formulas, Z3 may return `UNKNOWN` (reported explicitly as `[UNKNOWN]` rather than silently treated as a pass).

## 3. Clock Model

### Default: a single synchronous global clock

- By default, FormalRNM verifies designs under a **single-clock synchronous cycle model**: every `State` register advances on the same global tick `t -> t + 1`.
- All clocked procedural blocks (`always_ff`, `always @(posedge/negedge ...)`), concurrent assertions (`assert`/`assume`/`restrict`/`cover property`), and sampled-value functions (`$past`, `$rose`, `$fell`, `$stable`, `$changed`) must share a **single top-level 1-bit clock input** (or pure pass-through wire/port aliases of it) and the **same clock edge** (`posedge` or `negedge`).
- Unsupported timing constructs are **rejected at conversion time** (`ConvertError`) rather than silently collapsed onto the global tick. The following are accepted only in multi-clock mode (below):
  - Multiple clock domains or mixed `posedge`/`negedge` edges.
  - Derived or internally driven clocks, including event-driven RNM style such as `@(posedge comp_out)` or divided clocks.
  - Level-sensitive (`always @(vin)`) or dual-edge (`@(edge clk)`) event controls.
- Rejected in both modes:
  - `iff` event guards.
  - Delay-triggered `always` blocks (`always #1ns ...`), intra-procedural delays (`#5 x = 1;`), intra-assignment event controls, and `always_latch`.
- Inertial/transport `#delay` annotations on `assign #d`, `wire #d`, and `q <= #d rhs` are ignored under the zero-delay cycle model and emit explicit warnings in `TransitionSystem::warnings` / `BmcReport::warnings`.

### Multi-clock mode (`--multiclock`, `set_multiclock 1`, `multiclock = true` under `[design]`)

Clocks become ordinary signals whose edges the solver chooses, so clocks may have any phase and frequency relation unless `assume`s restrict them.

- **One tick is one simulation time slot** in which at least one input changes. Any number of inputs may change in the same tick. A clock period therefore takes at least two ticks: use a larger `--depth` than in the default mode.
- **Delta cycles:** Within a tick, events are resolved in stages, as in an event-driven simulator. Stage 0 holds the edges caused directly by inputs. Registers triggered in stage *k* update together (non-blocking semantics), and edges on signals that depend on them trigger further blocks in stage *k+1*. Hence a block clocked by a divided clock reads registers that the source clock has just updated.
- **Data sampling:** A block that triggers in stage 0 reads every input that does not feed its own event control with the value from *before* the tick. An input that changes together with a clock edge is therefore sampled with its old value, like a flop with a hold requirement; in simulation this case is a race. Inputs in the event control itself (`@(posedge comp)` with `comp = vin > vth`) are read with their new value.
- **Level-sensitive events** (`always @(vin)`) fire on every change of value, and once at tick 0.
- **Asynchronous resets** are ordinary events; in addition, a register holds its reset value for as long as the reset is active.
- **Assertions:** A concurrent assertion is evaluated at the edges of its own clock on values from before the tick (preponed sampling), and `$past` counts edges of that clock. `disable iff` uses current values and cancels pending obligations at any tick, not only at clock edges. Immediate assertions in combinational code are checked on the settled values of every tick.
- **Rejected:** Clocks that depend without delay on a register they trigger themselves (such as a self-timed ring), because the number of delta stages has no bound.
- k-induction closes less often in this mode, because any number of ticks may separate two edges of a clock. Try `--engine spacer`.

These rules are checked against Icarus Verilog by the co-simulation test (`tests/cosim`).

## 4. Resets, Initial State, and Procedural Drivers

- **Asynchronous resets (automatic structural inference):** A two-event sensitivity list containing one clock edge and one asynchronous reset edge (in either order: `@(posedge clk or negedge rst_n)` or `@(negedge rst_n or posedge clk)`) is accepted when the block body has a matching top-level `if` reset branch (`!rst_n`, `~rst_n`, `rst`, `rst_n == 1'b0`, etc.).
  - The reset takes effect **in the same cycle in which it is asserted**: the register reads as its reset value while the reset is active, and other logic sees that value without waiting for a clock edge. (If the reset depends on the register itself, it is modelled as synchronous, with a warning.) Reset pulses shorter than one clock cycle cannot be expressed in the single-clock model.
  - By default (`ConvertOptions::autoAsyncReset = true`), the reset branch supplies the cycle-0 initial state (`State::init`), i.e., **cycle 0 starts in the reset state** for registers assigned in that branch. Registers omitted from the reset branch remain unconstrained at cycle 0.
  - Pass `--no-reset` / `set_reset -none` (`autoAsyncReset = false`) to disable automatic async-reset extraction and leave all registers without `initial` blocks unconstrained at cycle 0.
- **Synchronous resets and unreset registers:** FormalRNM does **not** guess synchronous resets from signal names. Registers in single-edge blocks (`always_ff @(posedge clk)`) start **unconstrained** at cycle 0 unless initialized via an explicit reset override (`--reset <sig>` / `set_reset <sig> [-active_low|-active_high]`), an `initial` block, or a module-level variable initializer (`real v = 0.0;`, `logic [3:0] cnt = 4'd0;`).
- **Blocking assignments in clocked blocks:** Blocking assignments (`=`) to module-level variables inside clocked blocks update `blockingEnv` immediately for subsequent statements in the same block and also become next-state register updates (overridden by any non-blocking assignment `<=` to the same signal, matching IEEE 1800 active-before-NBA semantics). Block-local variables remain purely local.
- **Initializers vs. combinational drivers:** Regardless of source order, an `initial` block or variable declaration initializer targeting a signal driven combinationally (`always_comb`, `always @*`, or `assign`) is superseded by its combinational driver and emits a warning.
- **Multiple drivers:** Multiple procedural or continuous drivers (or overlapping bit-slice continuous drivers) targeting the same variable are rejected with `ConvertError` rather than letting the last driver silently win. Multi-driver nets require either a user-defined `nettype` resolution function or built-in `wand`/`wor`.

## 5. 2-State Bit-Vectors, Shifts, and Division by Zero

- Integral signals are modelled as **2-state bit-vectors** (`BitVec`).
- **`x`/`z` literals as values** (`y = 'x`, `default: q <= 4'bx`): every unknown bit is an **arbitrary value, chosen anew in every cycle**, with a warning. This is sound for assertions, which must hold for every choice. A *cover* that depends on such a value may be reported as reached although a simulator would show `X`. One use of the literal has one value per cycle, so it compares equal to itself.
- **Wildcard matching:** `casez`, `casex`, `case (...) inside`, `inside`, `==?`, and `!=?` are supported, including `inside` ranges with `$` bounds and `real` ranges. Wildcard bits (`?`/`z`, plus `x` where the construct allows it) are ignored in the comparison.
- **Rejected with `ConvertError`:** Tests for unknown bits, which have no meaning in a 2-state model: `=== 'x`, `!== 'x`, and items containing `x`/`z` in a plain `case`.
- **Mixed signedness:** If any operand of an expression is unsigned, all operands are extended as unsigned (IEEE 1800 §11.8), so `u13 >= s8` zero-extends `s8`.
- Per IEEE 1800 §11.4.10:
  - Arithmetic right shift (`>>>`) sign-fills only when the left operand/result is signed; unsigned `>>>` zero-fills identically to `>>`.
  - Shift amounts are treated as full-width unsigned integers; shift amounts wider than the shifted operand saturate to zero (or sign-fill for signed `>>>`) rather than wrapping modulo the operand width.
- Bit-vector division (`/`) and modulo (`%`) by zero return a **fresh unconstrained bit-vector variable** (sound 2-state over-approximation of SystemVerilog `X`), rather than Z3's fixed `bvudiv`/`bvsdiv`/`bvurem`/`bvsrem` totalization.

## 6. SVA Properties and `$past` History Guarding

- `assert property`, `assume property`, `restrict property` (lowered as formal `Assume`), and `cover property` / `cover sequence` are supported. Simulation-only `expect` statements are rejected.
- **`$past` history semantics:** `$past(x)`, `$past(x, N)`, gated `$past(x, N, gating)`, `$rose`, `$fell`, `$stable`, and `$changed` synthesize shift-register monitors and **disable checking of the enclosing assertion until enough clock cycles (or gated cycles) have elapsed since cycle 0** for valid history to exist.
- `disable iff` clears in-flight sequence/window obligation monitors. It does **not** clear value history: sampling continues while the property is disabled (IEEE 1800 §16.9.3), so `$past`, `$rose`, etc. in the first cycle after reset compare with values from during the reset. For example, `disable iff (!rst_n) $rose(rst_n) |-> ...` is checked at reset release. Guard with `$past(rst_n)` if a property should ignore values from the reset phase.

## 7. Verification Engines, k-Induction, and Soundness Checks

- **Combinational loops & unsatisfiable transition relations:** Combinational loops and cyclic initializers are rejected statically during AST conversion (and validated again by `IrValidator` before and after `IrSimplifier`). In addition, the prover unconditionally checks assumption-free transition-relation satisfiability on cyclic IR systems and treats an unsatisfiable transition relation as an error (`UNKNOWN`, `allPassed() == false`, non-zero exit code) across both BMC and k-Induction, with or without COI.
- **k-Induction & simple-path constraints:** `KInductionEngine` implements strong k-induction with **simple-path (loop-freedom) constraints** enabled by default (`simplePath = true`; disable via `--no-simple-path` / `set_simple_path false`), which eliminates spurious unreachable self-looping counterexamples on finite-state machines. True reachable invariants that remain non-inductive within the depth bound report bounded `[PASS]`.
- **Spacer engine (`--engine spacer`):** Runs BMC up to `--depth`, then passes every property that is still open to Z3's Spacer (IC3/PDR over Horn clauses). Spacer infers auxiliary invariants, such as a relation between an analog ramp and its digital code, that k-induction cannot find. Its answers are not trusted by themselves:
  - `[PROVEN]` requires that an ordinary solver, using the same encoding as BMC, confirms the invariant (initiation, consecution, and safety).
  - `[FAIL]` and `[COVERED]` require a concrete trace, which BMC searches for beyond `--depth`. Without a trace in time, the result is `[UNKNOWN]`.
  - Spacer may run forever, so it is limited to 10 s per property unless `--timeout` is given. An inconclusive run leaves the bounded result in place.
  - Neither engine subsumes the other; if one is inconclusive, try both.
- **Idle ticks:** In multi-clock mode the engines skip ticks in which no input in the property's cone of influence changes. Such ticks cannot change any state, so no violation or cover is lost.
- **Resource limits & parallelism:** Per-query Z3 `timeout` (`--timeout <ms>`) and `rlimit` (`--rlimit <N>`) bounds cleanly return `[UNKNOWN]`. Completing a counterexample with the signals outside the cone of influence is limited to 10 s by default; if it does not finish, those signals are shown as unknown. Also, independent properties check in parallel (`--jobs <N>` / `set_jobs <N>`) with deterministic output ordering.
- **Vacuity and COI lifting:** Assumption inconsistency and untriggered assertions produce warnings (or failures under `--strict-vacuity`). If Z3 returns `unknown` during a vacuity trigger check, the property is reported as inconclusive rather than falsely flagged vacuous. If COI counterexample lifting fails, pruned signals are marked explicitly unknown (`?` in tables, `'x'` in VCD) with a diagnostic warning—never silently fabricated as zeros.
