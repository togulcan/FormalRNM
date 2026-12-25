# Developer Guide

## Library Boundaries

Each library under `src/` owns its `include/` headers and `unittest/` suite:

| Library | Depends On | Owns |
| :--- | :--- | :--- |
| `supportlib` | STL only | Helpers without domain knowledge: worker pool, number parsing |
| `irlib` | STL only | Mixed-domain `TransitionSystem` IR (`BitVec` + exact rational `Real`): expressions, builders, interner, validator, printer |
| `transformlib` | `irlib` | IR to IR passes: simplifier, cone-of-influence pruning |
| `reportlib` | `irlib` | Results without a solver: `CheckReport`, traces, text reports, VCD writer |
| `exportlib` | `irlib`, `transformlib` | SMT-LIB2, VMT, and CHC writers |
| `frontendlib` | `irlib`, `transformlib`, `slang` | SV-RNM elaboration (`-DFORMAL`, `-G`) & AST conversion |
| `proverlib` | `irlib`, `transformlib`, `reportlib`, `exportlib`, `supportlib`, `Z3` | Z3 encoding, BMC, k-Induction & Spacer engines, consistency and vacuity checks |
| `replaylib` | `irlib`, `transformlib`, `reportlib` | Replay of traces with 64-bit floating-point numbers, as a simulator computes |
| `configlib` | `frontendlib`, `proverlib`, `supportlib`, `tomlplusplus` | `JobConfig`, the table of named options, TOML job loader |
| `sessionlib` | `configlib`, `exportlib`, `reportlib`, `replaylib` | Stateful `Session` lifecycle |
| `tcllib` | `sessionlib`, `libtcl` | Embedded Tcl interpreter & interactive REPL |
| `clilib` | `sessionlib`, `tcllib` | CLI argument parser & subcommand dispatcher |
| `pybindlib` | `sessionlib`, `nanobind` | Python module `_formalrnm` & waveform plotting helpers |

A library may use only the libraries above it in this table. The larger ones are divided further:

| Folder | Contents |
| :--- | :--- |
| `frontendlib/context` | State shared by all converters: signals, drivers, clocks, multi-clock mode |
| `frontendlib/types` | Types, aggregate layout, constant evaluation |
| `frontendlib/expr`, `stmt`, `hierarchy`, `assertion` | One converter per kind of syntax |
| `proverlib/encoding` | IR to Z3 terms, and Z3 models back to traces |
| `proverlib/search` | Unrolling, solver limits, and the search for one property |
| `proverlib/engines` | One class per engine, derived from `ModelChecker` |
| `proverlib/vacuity` | Contradictory designs or assumptions, unreachable triggers |
| `tcllib/commands` | Tcl commands, by topic |

### Where to Add Things

- **Proof engine:** derive from `ModelChecker` (`proverlib/include/model_checker.hpp`) implement `engineKind` and `run`, and create it in `ModelChecker::create`. The base class selects the properties, checks the design for contradictions, and collects the warnings.
- **Option:** add a row to `optionSpecs()` (`configlib/option_registry.cpp`); Tcl `set_option` then knows it. TOML keys are read in `job_config.cpp`, and command-line flags are rows in `clilib/cli_options.cpp`.
- **Export format:** add a writer class next to `chc_writer.cpp` in `exportlib`, and create it in `smt_writer.cpp`.
- **Tcl command:** add it to the file of its topic in `tcllib/commands`.

See [SEMANTICS.md](SEMANTICS.md) for FormalRNM's formal semantics, clock/reset rules, and solver limitations.

## Building for Development

FormalRNM uses [Conan 2](https://conan.io/) (`conanfile.py`) with CMake Presets. Ready-to-use profiles live in `conan/profiles/`:

- `conan/profiles/dev` — `RelWithDebInfo` (`-O2 -g`) for FormalRNM while consuming prebuilt `Release` binaries for dependencies (Tcl, Catch2, toml++, nanobind).
- `conan/profiles/debug` — unoptimized `Debug` (`-O0 -g`, full debug symbols) for FormalRNM with prebuilt `Release` dependencies (preset `conan-debug`, output in `build/Debug/`).
- `conan/profiles/release` — optimized `Release` build (preset `conan-release`, output in `build/Release/`).
- `conan/profiles/asan-ubsan` — `RelWithDebInfo` with AddressSanitizer + UndefinedBehaviorSanitizer applied only to FormalRNM (`&:`).

```bash
# One-time setup: create ~/.conan2/profiles/default
conan profile detect --exist-ok

# Install dependencies and generate CMakeUserPresets.json
conan install . -pr:h conan/profiles/dev -o werror=True --build=missing

# Configure and build using the Conan-generated preset
cmake --preset conan-relwithdebinfo
cmake --build --preset conan-relwithdebinfo --parallel
```

Or run the entire configure + build + test flow in one command:

```bash
conan build . -pr:h conan/profiles/dev -o werror=True --build=missing
```

Sanitizer build (ASan + LSan + UBSan):

```bash
conan install . -pr:h conan/profiles/asan-ubsan -o werror=True --build=missing
cmake --preset conan-relwithdebinfo
cmake --build --preset conan-relwithdebinfo --parallel
ASAN_OPTIONS=detect_leaks=1:detect_container_overflow=0 ctest --preset conan-relwithdebinfo --output-on-failure -j$(nproc)
```

*(Non-Conan fallback: `cmake -S . -B build -G Ninja -DTCL_ROOT=/path/to/tcl` still works if you prefer system-installed packages.)*

### Z3

Whether and how fast a property is proven depends on the version of Z3, so every build uses the same release. `cmake/BuildZ3.cmake` downloads it and builds it once per build folder, always optimized and without sanitizers.

- **Share one Z3 between build folders:** configure each with `-DFORMALRNM_Z3_PREFIX=/path/to/folder`.
- **Use an installed Z3:** configure with `-DZ3_ROOT=/path/to/z3`. It should be 5.0.0 or later; older versions can crash in Spacer.
- **Try another release:** configure with `-DFORMALRNM_Z3_VERSION=5.4.2`.
- **Upgrade:** change the version and its SHA-256 in `cmake/BuildZ3.cmake`, run all tests, and compare the times of the `design` tests with those of the old version.

## Running Tests

Add `-j$(nproc)` to run CTest suites in parallel. List all registered suites with `ctest --preset conan-relwithdebinfo -N`.

### All Tests
```bash
ctest --preset conan-relwithdebinfo --output-on-failure -j$(nproc)
```

### Unit Tests Only
```bash
# All C++ unit tests (ir, frontend, convert, bmc, report, session, tcl, cli, ...)
ctest --preset conan-relwithdebinfo --output-on-failure -R "^unit:"

# C++ + Python unit tests
ctest --preset conan-relwithdebinfo --output-on-failure -R "^(unit:|python:)"

# Single C++ unit suite
ctest --preset conan-relwithdebinfo --output-on-failure -R "^unit: bmc$"

# Python bindings directly
PYTHONPATH=build/RelWithDebInfo/python python3 -m unittest discover -s src/pybindlib/unittest -v
```

### Regression Tests Only
```bash
# All regressions (C++ e2e + Tcl regressions)
ctest --preset conan-relwithdebinfo --output-on-failure -R "regression:"

# Tcl regressions only (tests/regression/<category>/*.tcl)
ctest --preset conan-relwithdebinfo --output-on-failure -R "^tcl-regression:"

# Single regression category (frontend, arithmetic, analog_ams, prover, cover_vacuity, sv_language)
ctest --preset conan-relwithdebinfo --output-on-failure -L prover
ctest --preset conan-relwithdebinfo --output-on-failure -R "^tcl-regression: sv_language/"

# C++ e2e regressions only
ctest --preset conan-relwithdebinfo --output-on-failure -R "^regression:"

# Single Tcl regression (via CTest or directly with formalrnm)
ctest --preset conan-relwithdebinfo --output-on-failure -R "sar_adc_1lsb_proof"
./build/RelWithDebInfo/src/formalrnm tests/regression/arithmetic/sar_adc_1lsb_proof.tcl
```

### Published Designs
`tests/dragonphy`, `tests/opentitan_adc`, `tests/opentitan_adc_ctrl`, `tests/opentitan_adc_ctrl_ip`, and `tests/sar_adc` verify designs of other projects. `rtl/` holds their unmodified files; our checkers are next to it, and `verify.tcl` states the expected verdicts.

```bash
ctest --preset conan-relwithdebinfo --output-on-failure -L design
```

If k-induction cannot prove a property of a large design, prove lemmas about its counters and registers first and assume them in a second run, as `tests/opentitan_adc_ctrl` does. In a very large design, assume only the lemmas that a proof needs, and prove blocks such as clock crossings separately; see `tests/opentitan_adc_ctrl_ip`.

To add a design, check first that its licence allows a copy here. Keep its licence file, and record the repository and commit in the folder's `README.md`.

### Co-Simulation Against Icarus Verilog
`tests/cosim/cosim.py` simulates each design in Icarus with random stimulus, then has FormalRNM prove that the same inputs give the same outputs. CMake registers it as `cosim: icarus` if `iverilog` and `vvp` are found at configure time and the Python bindings are enabled.

```bash
ctest --preset conan-relwithdebinfo --output-on-failure -L cosim

# One design with more seeds; --keep saves the generated testbench and wrapper
PYTHONPATH=build/RelWithDebInfo/python python3 tests/cosim/cosim.py \
  --formalrnm build/RelWithDebInfo/src/formalrnm --multiclock --seeds 10 --keep /tmp/cosim \
  tests/cosim/multi_clock/ripple_divider.sv
```

With an ASan build, run it through CTest, which preloads the sanitizer runtime.

`--random N` checks `N` generated designs per clock mode instead (`tests/cosim/random_design.py`; CTest runs 10 as `cosim: random designs`). Use a different `--first-random` to try new ones. A failure names its seed; reproduce it with `--random 1 --first-random SEED --keep DIR`.

`tests/cosim/delays.py` generates testbenches with processes that contain delays, and compares every variable at every wake-up with the VCD file of Icarus (`cosim: delays`; needs no Python bindings).

```bash
# Search with new seeds
python3 tests/cosim/delays.py --formalrnm build/RelWithDebInfo/src/formalrnm --first 1000 --count 500
```

### Oracle Tests
These compare FormalRNM with a small independent implementation on random inputs. Seeds are fixed, so failures are reproducible, and each test prints how many results it compared.

```bash
ctest --preset conan-relwithdebinfo --output-on-failure -R "^oracle:"
```

| Source in `tests/` | What is checked | Compared with |
| --- | --- | --- |
| `engine_oracle_test.cpp` | BMC, k-induction, Spacer, vacuity check, SMT-LIB2 export | Exhaustive search over all states of small systems |
| `proven_cycles_test.cpp` | BMC and k-induction on designs with products of signals, with a failure in every cycle | Known failure cycles; exact enumeration of random systems |
| `irrational_trace_test.cpp` | Irrational numbers in traces, also in rebuilt signals | Roots from `std::sqrt`, to the last bit |
| `simplify_oracle_test.cpp` | IR simplifier, up to 80 bits and exact reals | The unsimplified term, by proof |
| `real_mux_oracle_test.cpp` | Frontend rewriting of real expressions with conditionals | Exact rational values for every selector value |
| `float_replay_oracle_test.cpp` | Floating-point replay of real expressions, to the last bit | slang's constant evaluation |
| `sva_oracle_test.cpp` | SVA sequences, implications, connectives, `disable iff`, sampled value functions | Evaluation attempts enumerated on the waveform |
| `multiclock_oracle_test.cpp` | Assertions under several clocks; single-clock and multi-clock verdicts | Edges and samples read off the waveform |

To search for new bugs, raise the number of seeds in the test's main loop.

### Audits
`tests/audit/` replays every trace of all examples and regression designs without Z3, compares engines with each other, and compares expressions with slang's own constant evaluation.

```bash
ctest --preset conan-relwithdebinfo --output-on-failure -R "^audit:"
```

### Stress Tests
`tests/stress/fuzz.py` generates designs whose verdicts are known in advance and compares every verdict, including the cycle of each failure. Checks that must fail are part of every design, so a tool that passes everything is caught as well.

```bash
ctest --preset conan-relwithdebinfo --output-on-failure -L stress

# Search with new seeds
python3 tests/stress/fuzz.py --formalrnm build/RelWithDebInfo/src/formalrnm --seed 1000 --count 500
```

| `--kind` | Designs | Expected verdicts from |
| --- | --- | --- |
| `rtl` | Statements, functions, tasks, memories, local variables, arrays of instances, reals | An interpreter in `rtl_gen.py` |
| `sva` | Nested, repeated, and named sequences, `disable iff`, guarded assertions, covers | Enumerating all matches on the trace (`sva_gen.py`) |
| `many` | Up to 84 instances of one checker, for every engine, COI setting, clock mode, and `--jobs` | The parameters of each instance |

With `--iverilog iverilog`, Icarus also confirms the values computed by the interpreter; CTest does this if Icarus is installed. Designs on which the solver runs out of time are counted as undecided. A failure names its seed and keeps the design; reproduce it with `--kind KIND --seed SEED --count 1`.

### Documentation
`docs: readme and examples` (`tests/docs_test.py`) runs the commands, the Python snippet and the quick example of the README and everything in `examples/`. It also checks that documented options and Tcl commands exist.

### Direct Catch2 Binaries (Fast TDD Loop)
Run individual test executables with Catch2 tag or name filters:

```bash
./build/RelWithDebInfo/src/irlib/unittest/irlib_tests
./build/RelWithDebInfo/src/frontendlib/unittest/frontendlib_tests "[frontend]"
./build/RelWithDebInfo/src/frontendlib/unittest/frontendlib_tests "[convert]"
./build/RelWithDebInfo/src/proverlib/unittest/proverlib_tests "[bmc]"
./build/RelWithDebInfo/src/reportlib/unittest/reportlib_tests "[vcd]"
./build/RelWithDebInfo/src/proverlib/unittest/proverlib_tests "*counter*"
./build/RelWithDebInfo/src/sessionlib/unittest/sessionlib_tests "[session]~[e2e]"
./build/RelWithDebInfo/src/tcllib/unittest/tcllib_tests "[tcl]~[e2e]"
./build/RelWithDebInfo/src/clilib/unittest/clilib_tests "[cli]~[e2e]"
./build/RelWithDebInfo/tests/smoke_test
./build/RelWithDebInfo/tests/e2e_regression_tests "[uvlo]"
```

## Adding New Tests

- **C++ unit test:** Add test cases under `src/<lib>/unittest/` using Catch2 tags (`[ir]`, `[frontend]`, `[convert]`, `[bmc]`, `[report]`, `[vcd]`, `[session]`, `[tcl]`, `[cli]`). `frontend_test_helpers.hpp` (library `formalrnm::frontend_testing`) compiles inline SystemVerilog.
- **Unsupported construct:** Add a line with the expected message to `tests/regression/frontend/rejection_messages.tcl`.
- **Command-line option:** Add a row to the table in `src/clilib/unittest/cli_options_test.cpp`, which checks the accepted commands and that `run` and `check` behave the same.
- **Co-simulation design:** Add a module to `tests/cosim/single_clock/` or `tests/cosim/multi_clock/`. Use scalar or packed ports, name clocks `clk` or `clk_a`/`clk_b`, and name resets `rst`, `rst_n`, `rst_a_n`, or similar.
- **Tcl regression test:**
  1. Place any new SV-RNM design under `tests/regression/designs/<name>.sv` (or `designs/multiclock/` if it needs `--multiclock`). Put assertions under `` `ifdef FORMAL ``. The audit and co-simulation tests pick up new designs automatically; list a design in `tests/cosim/skip.txt`, with the reason, if Icarus cannot run it.
  2. Create `tests/regression/<category>/<name>.tcl` under one of the category folders (`frontend`, `arithmetic`, `analog_ams`, `prover`, `cover_vacuity`, `sv_language`) sourcing `../common.tcl`:
     ```tcl
     source [file join [file dirname [info script]] .. common.tcl]

     read [file join $::designs_dir my_design.sv]
     expect_elab_ok my_design -top my_design

     expect_hold p_invariant 10
     expect_fail p_bug       10

     regression_done
     ```
  3. CMake (`tests/regression/CMakeLists.txt`) automatically discovers `<category>/*.tcl` files and registers them as `tcl-regression: <category>/<name>` with label `<category>`.
