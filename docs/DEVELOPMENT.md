# Developer Guide

## Library Boundaries

Each library under `src/` owns its `include/` headers and `unittest/` suite:

| Library | Depends On | Owns |
| :--- | :--- | :--- |
| `irlib` | STL only | Mixed-domain `TransitionSystem` IR (`BitVec` + exact rational `Real`) |
| `frontendlib` | `irlib`, `slang` | SV-RNM elaboration (`-DFORMAL`, `-G`) & AST conversion |
| `proverlib` | `irlib`, `Z3` | Z3 BMC, k-Induction & Spacer engines, COI pruning, vacuity checks, reporting & VCD writer |
| `sessionlib` | `frontendlib`, `proverlib`, `tomlplusplus` | Stateful `Session` lifecycle & TOML job loader |
| `tcllib` | `sessionlib`, `libtcl` | Embedded Tcl interpreter & interactive REPL |
| `clilib` | `sessionlib`, `tcllib` | CLI argument parser & subcommand dispatcher |
| `pybindlib` | `sessionlib`, `nanobind` | Python module `_formalrnm` & waveform plotting helpers |

See [SEMANTICS.md](SEMANTICS.md) for FormalRNM's formal semantics, clock/reset rules, and solver limitations.

## Building for Development

FormalRNM uses [Conan 2](https://conan.io/) (`conanfile.py`) with CMake Presets. Ready-to-use profiles live in `conan/profiles/`:

- `conan/profiles/dev` — `RelWithDebInfo` (`-O2 -g`) for FormalRNM while consuming prebuilt `Release` binaries for dependencies (Z3, Tcl, Catch2, toml++, nanobind).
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

*(Non-Conan fallback: `cmake -S . -B build -G Ninja -DZ3_ROOT=/path/to/z3 -DTCL_ROOT=/path/to/tcl` still works if you prefer system-installed packages.)*

## Running Tests

Add `-j$(nproc)` to run CTest suites in parallel. List all registered suites with `ctest --preset conan-relwithdebinfo -N`.

### All Tests
```bash
ctest --preset conan-relwithdebinfo --output-on-failure -j$(nproc)
```

### Unit Tests Only
```bash
# All C++ unit tests (ir, frontend, convert, bmc, vcd, session, tcl, cli)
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

### Direct Catch2 Binaries (Fast TDD Loop)
Run individual test executables with Catch2 tag or name filters:

```bash
./build/RelWithDebInfo/src/irlib/unittest/irlib_tests
./build/RelWithDebInfo/src/frontendlib/unittest/frontendlib_tests "[frontend]"
./build/RelWithDebInfo/src/frontendlib/unittest/frontendlib_tests "[convert]"
./build/RelWithDebInfo/src/proverlib/unittest/proverlib_tests "[bmc]"
./build/RelWithDebInfo/src/proverlib/unittest/proverlib_tests "[vcd]"
./build/RelWithDebInfo/src/proverlib/unittest/proverlib_tests "*counter*"
./build/RelWithDebInfo/src/sessionlib/unittest/sessionlib_tests "[session]~[e2e]"
./build/RelWithDebInfo/src/tcllib/unittest/tcllib_tests "[tcl]~[e2e]"
./build/RelWithDebInfo/src/clilib/unittest/clilib_tests "[cli]~[e2e]"
./build/RelWithDebInfo/tests/smoke_test
./build/RelWithDebInfo/tests/e2e_regression_tests "[uvlo]"
```

## Adding New Tests

- **C++ unit test:** Add test cases under `src/<lib>/unittest/` using Catch2 tags (`[ir]`, `[frontend]`, `[convert]`, `[bmc]`, `[vcd]`, `[session]`, `[tcl]`, `[cli]`).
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
