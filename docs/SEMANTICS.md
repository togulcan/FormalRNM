# FormalRNM Semantics & Design Choices

This document describes the exact formal semantics implemented by FormalRNM's SystemVerilog-to-IR frontend and Z3 prover, together with deliberate modelling abstractions and known limitations.

## 1. Real Arithmetic: Exact Rationals (Not IEEE-754 Doubles)

- `real` signals and constants are encoded as **exact mathematical rationals** in Z3 (`Real` sort), not IEEE-754 binary64 floating-point numbers.
- Exact decimal identities such as `0.1 + 0.2 == 0.3` and `(1.0 / 3.0) * 3.0 == 1.0` hold in FormalRNM, whereas binary floating-point simulators incur rounding error.
- **Implication for simulation correlation:** Near exact comparator thresholds, FormalRNM can disagree with a double-precision simulator, and a counterexample witness containing exact rational values (e.g., `121/50` or a point infinitesimally close to a boundary) may not reproduce identically in IEEE-754 simulation.
- **Replay in floating point:** Each counterexample and cover trace of a design with reals is therefore run again with 64-bit floating-point numbers. The replay takes the inputs and the uninitialised registers from the trace, and computes everything else with the operations of the source, in their order. If the assertion no longer fails, or the cover is no longer reached, in any cycle of the trace, a warning says so: `p: with 64-bit floating-point numbers, as in a simulator, this trace does not violate the assertion because of rounding; other traces still may`.
  - The verdict stays `[FAIL]` or `[COVERED]`, because it is about exact numbers. The solver often picks a value right on a limit although others break the property clearly. To tell the two apart, add a tolerance to the property (`v < 0.2 + 1e-9`) and check again: if it still fails, the failure is not a matter of rounding.
  - Proofs are not replayed. A property that is `[PROVEN]` with equality at a limit (`v <= 1.0`) may fail in a simulator by a rounding error; a tolerance avoids that.
  - Assumptions are not checked again in the replay. `**` is computed by repeated multiplication, and `shortreal` as `real`, so the last bits can differ from a simulator there. Without a value for something that matters, such as an integer division by zero, there is no warning.
  - Python gives the outcome as `result.cex.float_replay` (`REPRODUCED`, `NOT_REPRODUCED`, or `NOT_RUN`).
- Parameters are the exception: the SystemVerilog elaborator computes `localparam real LSB = 2.3 / 1023.0;` with doubles, and the proof uses the rounded result. A property at an exact boundary may therefore fail by a tiny amount. Write the division in the property itself if it must be exact.
- A real literal stands for the decimal number as written (`0.1` is exactly 1/10). slang provides only the nearest double, so literals with more than 17 significant digits are exact only if they are multiples of 2⁻²⁰.
- Implicit `real -> int` conversion rounds half away from zero, and `$rtoi` truncates toward zero (matching IEEE 1800), encoded with linear integer constraints.

## 2. Decidability: Linear vs. Nonlinear Real Arithmetic

- FormalRNM's `QF_BV` + `QF_LRA` decidability applies when real multiplications and divisions use **constant coefficients** (linear real arithmetic, including constant-conductance EEnet resolution).
- Multiplying or dividing two symbolic `real` signals produces **nonlinear real arithmetic** (`QF_NRA`), and combining nonlinear reals with bit-vector↔real domain bridges (`$itor`, `$rtoi`, implicit rounding) introduces nonlinear integer-real arithmetic (`QF_NIRA`).
- On nonlinear formulas, Z3 may return `UNKNOWN` (reported explicitly as `[UNKNOWN]` rather than silently treated as a pass).
- The bounded search keeps the fact that a property holds in the cycles before the current one. This changes no verdict, but it lets many nonlinear designs reach a much larger depth. If the depth is still out of reach, try `--engine kinduction`: an invariant that is inductive needs only a few cycles.

## 3. Clock Model

### Default: a single synchronous global clock

- By default, FormalRNM verifies designs under a **single-clock synchronous cycle model**: every `State` register advances on the same global tick `t -> t + 1`.
- All clocked procedural blocks (`always_ff`, `always @(posedge/negedge ...)`), concurrent assertions (`assert`/`assume`/`restrict`/`cover property`), and sampled-value functions (`$past`, `$rose`, `$fell`, `$stable`, `$changed`) must share a **single top-level 1-bit clock input** (or pure pass-through wire/port aliases of it) and the **same clock edge** (`posedge` or `negedge`).
- Unsupported timing constructs are **rejected at conversion time** (`ConvertError`) rather than silently collapsed onto the global tick. The following are accepted only in multi-clock mode (below):
  - Multiple clock domains or mixed `posedge`/`negedge` edges.
  - Derived or internally driven clocks, including event-driven RNM style such as `@(posedge comp_out)` or divided clocks.
  - Dual-edge (`@(edge clk)`) event controls, and level-sensitive blocks with an incomplete sensitivity list (see below).
  - Processes with delays (`initial begin rst = 1; #20 rst = 0; end`), except one that generates the clock. A process that does nothing but toggle one signal, such as `always #5 clk = ~clk;` or `initial begin clk = 0; forever #5 clk = ~clk; end`, takes the place of a clock input. The length of its delays then has no meaning.
- A level-sensitive block (`always @(a or b)`) is combinational logic if its results depend on nothing but the listed signals. If a signal is read but not listed, a simulator keeps an old value when that signal changes, so the block is rejected with the name of the signal. Multi-clock mode accepts it and models exactly that.
- Rejected in both modes:
  - `iff` event guards.
  - Delays in clocked blocks and in tasks, intra-assignment event controls, and `always_latch`.
  - `fork` blocks (`join`, `join_any`, `join_none`): parallel processes have no fixed order.
- Inertial/transport `#delay` annotations on `assign #d`, `wire #d`, and `q <= #d rhs` are ignored and emit explicit warnings in `TransitionSystem::warnings` / `BmcReport::warnings`: the assignment takes effect as if it had no delay.

- **Clock value:** Only the edge of the clock is modelled, not its level. If the design also reads the clock as data (`assign g = clk & en;`), the value read is arbitrary in every cycle, with a warning. This is sound for assertions, but failures and covers may be spurious. Multi-clock mode models the waveform.
- **Traces:** Tables of counterexamples and cover traces are printed only with `--show-trace` / `set_show_trace 1` / `show_trace = true` under `[check]`. Each row of a counterexample is one clock cycle and shows the values just before the clock edge that ends it. The table has no column for the clock, unless the design reads it as data. In the VCD file cycle *N* lasts from 10*N* to 10(*N*+1) ns, and the clock has its active edge at the end of each cycle.

### Multi-clock mode (`--multiclock`, `set_multiclock 1`, `multiclock = true` under `[design]`)

Clocks become ordinary signals whose edges the solver chooses, so clocks may have any phase and frequency relation unless `assume`s restrict them.

- **One tick is one simulation time slot** in which at least one input changes. Any number of inputs may change in the same tick. A clock period therefore takes at least two ticks: use a larger `--depth` than in the default mode.
- **Delta cycles:** Within a tick, events are resolved in stages, as in an event-driven simulator. Stage 0 holds the edges caused directly by inputs. Registers triggered in stage *k* update together (non-blocking semantics), and edges on signals that depend on them trigger further blocks in stage *k+1*. Hence a block clocked by a divided clock reads registers that the source clock has just updated.
- **Data sampling:** A block that triggers in stage 0 reads every input that does not feed its own event control with the value from *before* the tick. An input that changes together with a clock edge is therefore sampled with its old value, like a flop with a hold requirement; in simulation this case is a race. Inputs in the event control itself (`@(posedge comp)` with `comp = vin > vth`) are read with their new value.
- **Level-sensitive events** (`always @(vin)`) fire on every change of value, and once at tick 0. Edge events (`posedge`, `negedge`, and `edge`, which means either of them) need a preceding value and never fire at tick 0.
- **Asynchronous resets** are ordinary events; in addition, a register holds its reset value for as long as the reset is active.
- **Assertions:** A concurrent assertion is evaluated at the edges of its own clock on values from before the tick (preponed sampling), and `$past` counts edges of that clock. `disable iff` uses current values and cancels pending obligations at any tick, not only at clock edges. Immediate assertions in combinational code are checked on the settled values of every tick.
- **Rejected:** Clocks that depend without delay on a register they trigger themselves (such as a self-timed ring), because the number of delta stages has no bound.
- **Traces:** Each row of a counterexample is one tick and shows the values after the tick has settled, including the clocks. In the VCD file tick *N* starts at *N* ns. Messages count ticks as well (`[FAIL] p at tick 3`); in the Python API the number is still called `cycle` and `fail_cycle`.
- k-induction closes less often in this mode, because any number of ticks may separate two edges of a clock. Try `--engine spacer`.

#### Delays

`always #5 ...`, and `#` delays in `always` and `initial` blocks, are modelled exactly:

- **Time:** A tick is either the moment at which the next process with a delay wakes up, or a change of inputs. Processes whose delays end at the same time wake up in the same tick. Between two wake-ups, inputs may change any number of times, or not at all. They never change in the same tick as a wake-up, since such a change is the same as one just before or just after it. The same holds for clocks that are inputs: they have no time relation to the delays.
- **Units:** A delay counts in the time unit of its module and is rounded to its time precision. Without a `` `timescale ``, both are 1 ns.
- **Order within a tick:** The processes that wake up read the values from before the tick. Assignments with `=` take effect first and trigger other blocks; those with `<=` take effect after that. A register whose clock is assigned with `=` therefore samples the old value of data assigned with `<=`, but the new value of data assigned with `=`. If a process reads what another one assigns with `=` in the same tick, a simulator may show the old or the new value. FormalRNM uses the old one and warns about the race.
- **Start:** Code before the first delay runs at time 0 and gives initial values. It triggers no edges.
- **`$finish`** (or `$stop`) after a delay ends the simulation: nothing changes any more, not even an input. It must not be inside an `if` or a loop other than `repeat` and `forever`.
- **Loops:** `forever` and `repeat` with a constant count may contain delays. `if`, `case`, `for`, and `while` statements that contain delays are rejected, and so are delays that are not constant or round to 0, a mix of `#` and `@` in one process, `x = #d y` in a process with other delays, and variables that a process assigns with both `=` and `<=` after a delay.
- **Cost:** Every wake-up is a tick, so `#1000` next to a clock with a half period of 5 takes 200 ticks. Shorten long waits for verification. Proofs are easiest if the wake-ups repeat after at most 48 steps. For delays with a small common divisor (`#3.333` and `#5.001`), each process gets a counter of its own, which is slower and harder to prove. If the design has no inputs, a bounded check only computes one simulation run and is fast at any depth.

These rules are checked against Icarus Verilog by the co-simulation tests (`tests/cosim`).

## 4. Resets, Initial State, and Procedural Drivers

- **Asynchronous resets (automatic structural inference):** A two-event sensitivity list containing one clock edge and one asynchronous reset edge (in either order: `@(posedge clk or negedge rst_n)` or `@(negedge rst_n or posedge clk)`) is accepted when the block body has a matching top-level `if` reset branch (`!rst_n`, `~rst_n`, `rst`, `rst_n == 1'b0`, etc.).
  - The reset takes effect **in the same cycle in which it is asserted**: the register reads as its reset value while the reset is active, and other logic sees that value without waiting for a clock edge. (If the reset depends on the register itself, it is modelled as synchronous, with a warning.) Reset pulses shorter than one clock cycle cannot be expressed in the single-clock model.
  - By default (`ConvertOptions::autoAsyncReset = true`), the reset branch supplies the cycle-0 initial state (`State::init`), i.e., **cycle 0 starts in the reset state** for registers assigned in that branch. Registers omitted from the reset branch remain unconstrained at cycle 0.
  - Pass `--no-reset` / `set_reset -none` (`autoAsyncReset = false`) to disable automatic async-reset extraction and leave all registers without `initial` blocks unconstrained at cycle 0.
- **Synchronous resets and unreset registers:** FormalRNM does **not** guess synchronous resets from signal names. Registers in single-edge blocks (`always_ff @(posedge clk)`) start **unconstrained** at cycle 0 unless initialized via an explicit reset override (`--reset <sig>` / `set_reset <sig> [-active_low|-active_high]`), an `initial` block, or a module-level variable initializer (`real v = 0.0;`, `logic [3:0] cnt = 4'd0;`).
- **Assertions in `initial` blocks:** Immediate assertions (`assert`, `assume`, `cover`) in an `initial` block are evaluated once, on the settled values of cycle 0. The block may contain a delay of at most one step of the time precision (`#1ps`, `#1step`), because nothing can happen before it ends. Longer delays, and assignments after a delay, need multi-clock mode (section 3). Concurrent assertions in `initial` blocks are rejected.
- **Assignments in `initial` blocks:** A variable that the block reads before it assigns it has the value of its declaration (`int i = 1; initial begin x = i; i = 3; end` gives `x == 1`). Without an initializer, this is 0 for 2-state and `real` types, and otherwise an arbitrary value, with a warning.
- **Blocking assignments in clocked blocks:** Blocking assignments (`=`) to module-level variables inside clocked blocks update `blockingEnv` immediately for subsequent statements in the same block and also become next-state register updates (overridden by any non-blocking assignment `<=` to the same signal, matching IEEE 1800 active-before-NBA semantics). Block-local variables remain purely local.
- **Concatenation targets:** `{carry, sum} = a + b` works in continuous, blocking, and non-blocking assignments and for output port connections. All selects in the target are resolved before any part is written. A target that assigns the same bit twice (`{a, a} = x`) is rejected, because the result would depend on evaluation order. Streaming targets (`{<<{a}} = x`) are not supported.
- **Initializers vs. combinational drivers:** Regardless of source order, an `initial` block or variable declaration initializer targeting a signal driven combinationally (`always_comb`, `always @*`, or `assign`) is superseded by its combinational driver and emits a warning.
- **Multiple drivers:** Multiple procedural or continuous drivers (or overlapping bit-slice continuous drivers) targeting the same variable are rejected with `ConvertError` rather than letting the last driver silently win. Multi-driver nets require either a user-defined `nettype` resolution function or built-in `wand`/`wor`.

- **Undriven bits:** A signal without any driver is a free input. If only some bits of a vector or packed struct are driven, the others are arbitrary values in every cycle, with a warning; they are not 0.
- **`=` after `<=`:** A blocking assignment to a variable that already has a pending non-blocking assignment in the same block is rejected.

### Functions, tasks, and local variables

- Functions and tasks are inlined at every call. They read module variables with their value at the time of the call. Immediate assertions and assumptions inside them apply only when the call is reached, including through `&&`, `||`, `->`, and `?:`.
- Tasks and `void` functions called as statements may assign module variables. A function called *in an expression* may not; this is rejected.
- A simulator does not re-evaluate a combinational block when a variable changes that is read only inside a task. FormalRNM always uses the current value and warns.
- **Loop variables declared in the module** (`integer i;`, then `for (i = 0; ...)` in one or more blocks) are private to each loop and do not appear in traces, provided that they are used only inside loops that initialize them. Otherwise they are ordinary variables.
- **Full `case`:** A `case` without `default` whose items cover all values of a selector of up to 10 bits assigns on all paths, so it infers no latch.
- **`**`** needs a constant integer exponent of at most 64, for example the variable of an unrolled loop. A `real` result also allows negative exponents down to -64.
- **Random functions** (`$random`, `$urandom`, `$dist_*`) return an arbitrary 32-bit value at each call, with a warning. The generator, its seed, and its distribution are not modelled: assertions are checked for every possible value, but a failure or cover may need one that the distribution never returns.
- **Static local variables of clocked blocks** (`static int n = 0;`) keep their value between executions and appear in traces as `block.n`. Any other local variable of a 4-state type that is read before it is assigned has an arbitrary value, with a warning; automatic 2-state and `real` ones start at 0.

### Indices that are signals

- Reads and writes such as `mem[addr]`, `v[i]`, and `v[i+:4]` become a choice between all elements (at most 1024). Large memories are therefore expensive.
- A write outside the range has no effect. A read outside the range gives an arbitrary value, with a warning if that can happen. (Simulators return `x`, or 0 for 2-state and `real` types.)

## 5. 2-State Bit-Vectors, Shifts, and Division by Zero

- Integral signals are modelled as **2-state bit-vectors** (`BitVec`).
- **`x`/`z` literals as values** (`y = 'x`, `default: q <= 4'bx`): every unknown bit is an **arbitrary value, chosen anew in every cycle**, with a warning. This is sound for assertions, which must hold for every choice. A *cover* that depends on such a value may be reported as reached although a simulator would show `X`. One use of the literal has one value per cycle, so it compares equal to itself.
- **Wildcard matching:** `casez`, `casex`, `case (...) inside`, `inside`, `==?`, and `!=?` are supported, including `inside` ranges with `$` bounds and `real` ranges. Wildcard bits (`?`/`z`, plus `x` where the construct allows it) are ignored in the comparison.
- **Rejected with `ConvertError`:** Tests for unknown bits, which have no meaning in a 2-state model: `=== 'x`, `!== 'x`, and items containing `x`/`z` in a plain `case`.
- **`$isunknown`** is always 0, with a warning: `assert property (!$isunknown(y))` passes without checking anything.
- **Mixed signedness:** If any operand of an expression is unsigned, all operands are extended as unsigned (IEEE 1800 §11.8), so `u13 >= s8` zero-extends `s8`.
- Per IEEE 1800 §11.4.10:
  - Arithmetic right shift (`>>>`) sign-fills only when the left operand/result is signed; unsigned `>>>` zero-fills identically to `>>`.
  - Shift amounts are treated as full-width unsigned integers; shift amounts wider than the shifted operand saturate to zero (or sign-fill for signed `>>>`) rather than wrapping modulo the operand width.
- Bit-vector division (`/`) and modulo (`%`) by zero return a **fresh unconstrained bit-vector variable** (sound 2-state over-approximation of SystemVerilog `X`), rather than Z3's fixed `bvudiv`/`bvsdiv`/`bvurem`/`bvsrem` totalization.

## 6. SVA Properties and `$past` History Guarding

- `assert property`, `assume property`, `restrict property` (lowered as formal `Assume`), and `cover property` / `cover sequence` are supported. Simulation-only `expect` statements are rejected.
- `p implies q` evaluates both operands from the same cycle, so it equals `p |-> q` only if `p` takes no time. A sequence as the left operand of `implies` is rejected.
- **Property names** are hierarchical: `u_ch[1].u_lim.c_max`, `g[3].chk`. Properties with the same label in one scope get a suffix (`chk`, `chk#2`). Where a property is selected by name, a bare label such as `c_max` selects it in *all* instances.
- **Sequences:** Fixed and bounded delays (`##N`, `##[m:n]`), consecutive repetition (`[*n]`, `[*m:n]` with `m >= 1`), `or`, nesting, and named sequences and properties with arguments. A consequent may have a ranged delay only before its last step. A repeated sequence is rejected as an operand of `and` or `not`, and of `or` in a consequent. Unbounded ranges, `[->n]`, `[=n]`, `throughout`, `within`, `intersect`, `first_match`, local variables, and liveness operators (`s_eventually`, `until`, ...) are rejected.
- `default clocking` gives the clock to every property in its scope that has none and is not inside a clocked block. `default disable iff` applies to every property in its scope without its own `disable iff`.
- Checkers attached with `bind` are supported, also with parameters and to modules with several instances. Their properties are named after the instance (`u_adc.chk.a_range`).
- A concurrent assertion inside procedural code (`if (en) assert property (...)`) starts an attempt only in cycles in which the statement is reached.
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
- **Exit code:** `check` and `run` exit with 0 only if something was established. A design without properties, or with assumptions that contradict each other within the depth, gives 1, even without `--strict-vacuity`.
- **Resource limits & parallelism:** Per-query Z3 `timeout` (`--timeout <ms>`) and `rlimit` (`--rlimit <N>`) bounds cleanly return `[UNKNOWN]`. Completing a counterexample with the signals outside the cone of influence is limited to 10 s by default; if it does not finish, those signals are shown as unknown. Also, independent properties check in parallel (`--jobs <N>` / `set_jobs <N>`) with deterministic output ordering.
- **Real values in traces** are exact. They are printed as a decimal if 12 decimals suffice (`1.45`), and otherwise as a fraction with an approximation (`1/3 (~0.333333)`). VCD files contain the nearest double.
- **Irrational values:** With products of signals, a trace can need an irrational number: `x * x != 2.0` fails only for the square root of 2. Such a value is printed as `~1.41421 (irrational)`. The exact number is the root of a polynomial, which Python gives as `value.rational`, with `value.is_irrational` set and the nearest double in `value.approx`. The floating-point replay starts from the nearest double, so it often warns that such a trace does not violate the assertion in a simulator.
- **Vacuity and COI lifting:** Assumption inconsistency and untriggered assertions produce warnings (or failures under `--strict-vacuity`). If Z3 returns `unknown` during a vacuity trigger check, the property is reported as inconclusive rather than falsely flagged vacuous. If COI counterexample lifting fails, pruned signals are marked explicitly unknown (`?` in tables, `'x'` in VCD) with a diagnostic warning—never silently fabricated as zeros.
