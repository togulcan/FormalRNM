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

## 3. Single Synchronous Global Clock Model

- FormalRNM verifies designs under a **single-clock synchronous cycle model**: every `State` register advances on the same global tick `t -> t + 1`.
- All clocked procedural blocks (`always_ff`, `always @(posedge/negedge ...)`), concurrent assertions (`assert`/`assume`/`restrict`/`cover property`), and sampled-value functions (`$past`, `$rose`, `$fell`, `$stable`, `$changed`) must share a **single unconstrained top-level 1-bit clock input** (or pure pass-through wire/port aliases of it) and the **same clock edge** (`posedge` or `negedge`).
- Unsupported timing constructs are **rejected at conversion time** (`ConvertError`) rather than silently collapsed onto the global tick:
  - Multiple clock domains or mixed `posedge`/`negedge` edges.
  - Derived or internally driven clocks, including event-driven RNM style such as `@(posedge comp_out)` or divided clocks.
  - Level-sensitive (`always @(vin)`) or dual-edge (`@(edge clk)`) event controls and `iff` event guards.
  - Delay-triggered `always` blocks (`always #1ns ...`), intra-procedural delays (`#5 x = 1;`), intra-assignment event controls, and `always_latch`.
- Inertial/transport `#delay` annotations on `assign #d`, `wire #d`, and `q <= #d rhs` are ignored under the zero-delay cycle model and emit explicit warnings in `TransitionSystem::warnings` / `BmcReport::warnings`.

## 4. Resets, Initial State, and Procedural Drivers

- **Asynchronous resets (automatic structural inference):** A two-event sensitivity list containing one clock edge and one asynchronous reset edge (in either order: `@(posedge clk or negedge rst_n)` or `@(negedge rst_n or posedge clk)`) is accepted when the block body has a matching top-level `if` reset branch (`!rst_n`, `~rst_n`, `rst`, `rst_n == 1'b0`, etc.).
  - The asynchronous reset is **modelled as synchronous** in the next-state relation.
  - By default (`ConvertOptions::autoAsyncReset = true`), the reset branch supplies the cycle-0 initial state (`State::init`), i.e., **cycle 0 starts in the reset state** for registers assigned in that branch. Registers omitted from the reset branch remain unconstrained at cycle 0.
  - Pass `--no-reset` / `set_reset -none` (`autoAsyncReset = false`) to disable automatic async-reset extraction and leave all registers without `initial` blocks unconstrained at cycle 0.
- **Synchronous resets and unreset registers:** FormalRNM does **not** guess synchronous resets from signal names. Registers in single-edge blocks (`always_ff @(posedge clk)`) start **unconstrained** at cycle 0 unless initialized via an explicit reset override (`--reset <sig>` / `set_reset <sig> [-active_low|-active_high]`), an `initial` block, or a module-level variable initializer (`real v = 0.0;`, `logic [3:0] cnt = 4'd0;`).
- **Blocking assignments in clocked blocks:** Blocking assignments (`=`) to module-level variables inside clocked blocks update `blockingEnv` immediately for subsequent statements in the same block and also become next-state register updates (overridden by any non-blocking assignment `<=` to the same signal, matching IEEE 1800 active-before-NBA semantics). Block-local variables remain purely local.
- **Initializers vs. combinational drivers:** Regardless of source order, an `initial` block or variable declaration initializer targeting a signal driven combinationally (`always_comb`, `always @*`, or `assign`) is superseded by its combinational driver and emits a warning.
- **Multiple drivers:** Multiple procedural or continuous drivers (or overlapping bit-slice continuous drivers) targeting the same variable are rejected with `ConvertError` rather than letting the last driver silently win. Multi-driver nets require either a user-defined `nettype` resolution function or built-in `wand`/`wor`.

## 5. 2-State Bit-Vectors, Shifts, and Division by Zero

- Integral signals are modelled as **2-state bit-vectors** (`BitVec`).
- 4-state integer literals containing `x`/`z` bits (`'x`, `'z`, `4'b1x0z`) and `casez`/`casex`/`case inside` statements are rejected with `ConvertError` instead of silently coercing unknown bits to `0`.
- Per IEEE 1800 §11.4.10:
  - Arithmetic right shift (`>>>`) sign-fills only when the left operand/result is signed; unsigned `>>>` zero-fills identically to `>>`.
  - Shift amounts are treated as full-width unsigned integers; shift amounts wider than the shifted operand saturate to zero (or sign-fill for signed `>>>`) rather than wrapping modulo the operand width.
- Bit-vector division (`/`) and modulo (`%`) by zero return a **fresh unconstrained bit-vector variable** (sound 2-state over-approximation of SystemVerilog `X`), rather than Z3's fixed `bvudiv`/`bvsdiv`/`bvurem`/`bvsrem` totalization.

## 6. SVA Properties and `$past` History Guarding

- `assert property`, `assume property`, `restrict property` (lowered as formal `Assume`), and `cover property` / `cover sequence` are supported. Simulation-only `expect` statements are rejected.
- **`$past` history semantics:** `$past(x)`, `$past(x, N)`, gated `$past(x, N, gating)`, `$rose`, `$fell`, `$stable`, and `$changed` synthesize shift-register monitors and **disable checking of the enclosing assertion until enough non-disabled (or gated) cycles have elapsed** for valid history to exist.
- `disable iff` clears in-flight sequence/window obligation monitors and history guards.

## 7. Verification Engines, k-Induction, and Soundness Checks

- **Combinational loops & unsatisfiable transition relations:** Combinational loops and cyclic initializers are rejected statically during AST conversion (and validated again by `IrValidator` before and after `IrSimplifier`). In addition, the prover unconditionally checks assumption-free transition-relation satisfiability on cyclic IR systems and treats an unsatisfiable transition relation as an error (`UNKNOWN`, `allPassed() == false`, non-zero exit code) across both BMC and k-Induction, with or without COI.
- **k-Induction & simple-path constraints:** `KInductionEngine` implements strong k-induction with **simple-path (loop-freedom) constraints** enabled by default (`simplePath = true`; disable via `--no-simple-path` / `set_simple_path false`), which eliminates spurious unreachable self-looping counterexamples on finite-state machines. True reachable invariants that remain non-inductive within the depth bound report bounded `[PASS]`.
- **Resource limits & parallelism:** Per-query Z3 `timeout` (`--timeout <ms>`) and `rlimit` (`--rlimit <N>`) bounds cleanly return `[UNKNOWN]`; independent properties check in parallel (`--jobs <N>` / `set_jobs <N>`) with deterministic output ordering.
- **Vacuity and COI lifting:** Assumption inconsistency and untriggered assertions produce warnings (or failures under `--strict-vacuity`). If Z3 returns `unknown` during a vacuity trigger check, the property is reported as inconclusive rather than falsely flagged vacuous. If COI counterexample lifting fails, pruned signals are marked explicitly unknown (`?` in tables, `'x'` in VCD) with a diagnostic warning—never silently fabricated as zeros.
