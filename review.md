# FormalRNM Code & Test Review
I read the whole C++ core from GitHub: IR, Z3 encoder, the BMC, k-induction,
COI and vacuity engines, counterexample lifting, the slang frontend, the CI
setup, and samples of every test suite. I didn't build or run anything, and I
only skimmed the Tcl, CLI and Python layers. Everything below comes from
reading the code.

---

## Overall opinion

The prover is well built. The weak point is the SV→IR frontend: it silently
changes the meaning of some designs, so a PASS or PROVEN result can be wrong
for designs outside a fairly narrow style. The tests mostly can't catch this,
because nearly all of them confirm the tool's own interpretation of SV rather
than comparing against an independent reference.

---

## What's done well

- **Clean layering.** IR, frontend, prover, session, then Tcl/CLI/Python.
  Each library has its own tests, and the code is readable C++20.
- **Solid prover core** (`src/proverlib/z3_encoder.cpp`, `bmc_engine.cpp`):
  - Incremental push/pop solving, per-cycle memoization, and a separate cone
    of influence for each property.
  - COI keeps every assumption, which is the correct, safe choice.
  - Real→int conversion is encoded with linear integer constraints, and the
    rounding (half away from zero, and truncation for `$rtoi`) is correct.
  - k-induction uses strong induction properly.
  - Counterexample lifting rebuilds pruned signals one cycle at a time.
- **Good SVA lowering** (`src/frontendlib/assertion_converter.cpp`):
  - `##[m:n]` is handled with pending-obligation shift registers.
  - `disable iff` clears the in-flight monitors.
  - A bare sequence is treated as `1 |-> seq`.
  - Covers require the antecedent to fire, so they aren't hit trivially.
- **Useful extras:** vacuity and assumption-consistency checks, exact
  rational values in counterexamples, explicit `UNKNOWN` handling, and CI
  that runs ASan, UBSan and `-Werror`.

---

## Correctness problems (most serious first)

"Missed bug" means the tool can say PASS or PROVEN for a design that is
actually broken.

| # | Issue | Where | Effect |
|---|-------|-------|--------|
| 1 | **One implicit global clock.** Every `@(posedge X)` advances on the same tick. Clock edge, clock domain and assertion clocks are ignored. `@(posedge comp_out)`, `@(vin)` and `always #1ns ...` all become "every cycle". | `symbol_converter.cpp` `convertSequentialBlock` | Wrong semantics either way, and event-driven style is very common in RNM |
| 2 | **Blocking assignments to module-level signals in clocked or event blocks are dropped.** Only nonblocking assignments become next-state. `always @(posedge clk) vout = ...;` leaves `vout` as a free input. | same function | False failures; covers can be hit falsely |
| 3 | **`>>>` always sign-fills**, even when the left operand is unsigned. For `logic [7:0]`, `8'h80 >>> 1` gives `C0` instead of `40`. | encoder `AShr` and `evalConstBits` | Missed bugs |
| 4 | **Shift amounts are cut down to the width of the shifted value.** For an 8-bit `d`, `d >> 256` becomes a shift by 0. | `resizeBV(b, a.width)` in the encoder | Missed bugs |
| 5 | **X/Z bits become 0.** `'x` used as don't-care and `4'b1x0z` literals turn into fixed values. | `TypeConverter::svIntToIr` | Explores fewer behaviours than exist, so bugs can be missed |
| 6 | **Synchronous reset is detected by name.** Any `if (<name containing "rst"/"reset">)` counts as reset, including `first`, `burst`, `worst`. That branch's values become the initial state. | `matchesResetCond` | Invents an initial state, so bugs can be missed |
| 7 | **An unsatisfiable transition relation isn't detected on the default path.** A combinational loop such as `assign osc = ~osc;` (or `assign #5 ...` once the delay is dropped) makes every check UNSAT. You get PASS or PROVEN with only a misleading "precondition never triggered" warning, and exit code 0. Only the non-COI BMC path checks this, and only for BMC. | BMC COI path checks consistency only when assumptions exist | Can report PASS for the affected properties |
| 8 | **`$past(x, n, gating)` silently ignores the gating argument.** | `convertSystemCall` | Wrong semantics |
| 9 | **`restrict property` is silently dropped.** Formal tools should treat it as an assumption. | `mapAssertionKind` | False failures |
| 10 | **Multiple procedural drivers: the last one silently wins.** | `bindWireDriver` / `bindStateNext` | Wrong semantics |
| 11 | **`initial x = ...` combined with `always @*` writing `x` depends on source order.** If `initial` comes later, `x` becomes a constant. | `bindStateInit` | Wrong semantics |
| 12 | **BV divide or modulo by zero gives Z3's fixed result** (all ones, or the dividend) instead of SV's X. | encoder | Can miss bugs |
| 13 | **Module-level variable initializers** (`real v = 0.0;`) appear not to be applied. Only net initializers are handled. | `convertScope` | False failures |

The common theme: `TransitionSystem::warnings` exists, but the frontend never
writes to it. Ignored delays, clocks, `restrict`, gating arguments and X bits
should at least produce warnings, and unsupported cases should fail
elaboration rather than continue silently.

---

## Design choices to document

- **Real numbers are exact rationals, not IEEE doubles.** `0.1 + 0.2 == 0.3`
  holds in FormalRNM, and the tests rely on this. A result can therefore
  disagree with simulation near thresholds, and a counterexample may not
  reproduce in a simulator.
- **The "QF_LRA" claim holds only for constant coefficients.** Multiplying
  two real signals is nonlinear arithmetic, and mixing in BV→int conversion
  adds nonlinear integer arithmetic. Expect `UNKNOWN` results.
- **Resets are handled as follows:**
  - The initial state is always the reset state.
  - An asynchronous reset is modelled as synchronous.
  - The async reset must be the *second* event in the sensitivity list.
- **`$past` disables the assertion until enough history exists.** This is
  reasonable, but it is a semantic choice.
- **k-induction has no simple-path constraints,** so many true properties
  will stay "bounded pass". Z3's Spacer (PDR) engine would be a natural
  upgrade.

---

## Tests

### Strengths
- IR-level prover tests are separate from the frontend.
- Real k=2 and k=3 induction cases are tested.
- Tcl regressions cover PASS, FAIL, PROVEN and COVERED results.
- Some end-to-end tests check counterexample depth (e.g. `failCycle >= 4`).

### Weaknesses
- **Frontend tests are mostly structural.** `convert_test.cpp` mainly checks
  `def != nullptr` and `kind == Wire`, so a wrong translation passes. That's
  why bugs 1–13 slip through.
- **The oracle is circular.** The regression designs and their expected
  results come from the same author and the same semantic assumptions.
  Nothing is checked against an independent reference such as a simulator,
  slang's constant evaluator, or another formal tool.
- **Regressions check only the status string.** Counterexamples are never
  replayed to confirm they really violate the property.
- **No negative tests** for the edge cases above: unsigned `>>>`, wide shift
  amounts, `'x`, blocking assignments in `always_ff`, multiple clocks,
  `restrict`, combinational loops.

### Highest-value additions
1. **Differential test the expression encoder against slang's own
   `EvalContext`** using random constant expressions. This would have caught
   #3 and #4 immediately.
2. **Replay every FAIL/COVERED trace** through a concrete IR evaluator.
3. **Run Verilator or Icarus co-simulation** on random stimulus for the
   regression designs.
4. **Treat an unsatisfiable transition relation as an error,** and add a
   combinational-loop check in the frontend.

---

## Minor code notes
- The `hasState` loop and the COI vs. non-COI BMC paths are duplicated in
  several places.
- Counterexample lifting falls back to zero-filling silently; it should warn.
- Z3 `unknown` during the vacuity trigger check is treated as "not
  triggered".

What it would take to become relevant:

Soundness first. Fix the frontend semantics, emit warnings for anything it ignores, and reject unsupported constructs. One wrong PROVEN result destroys trust permanently.
Support how RNM is actually written. Event-driven @(posedge comp) blocks, multiple clocks and rates, user-defined nettypes (EEnet-style), and #delay semantics.
Stronger engines. IC3/PDR (for example Z3's Spacer engine), interval or abstraction-refinement, and automatic invariant generation.
Interoperability. Export to SMT-LIB or BTOR-like formats and integrate with SymbiYosys-style flows, so the tool fits existing verification environments.
Evidence. Results on real third-party designs, a public benchmark set, and papers or talks at venues like DVCon, DAC or FMCAD.
A story for model fidelity. Tie RNM models to SPICE results, for example through correlation checks or automatically generated assumptions.