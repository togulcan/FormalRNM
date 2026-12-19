# Developer Guide

## Library Boundaries

Each library under `src/` owns its `include/` headers and `unittest/` suite:

| Library | Depends On | Owns |
| :--- | :--- | :--- |
| `irlib` | STL only | Mixed-domain `TransitionSystem` IR (`BitVec` + exact `Real`) |
| `frontendlib` | `irlib`, `slang` | SV-RNM elaboration (`-DFORMAL`, `-G`) & AST conversion |
| `proverlib` | `irlib`, `Z3` | Z3 BMC engine (`QF_BV` + `QF_LRA`), report formatting & VCD writer |
| `sessionlib` | `frontendlib`, `proverlib`, `tomlplusplus` | Stateful `Session` lifecycle & TOML job loader |
| `tcllib` | `sessionlib`, `libtcl` | Embedded Tcl interpreter & interactive REPL |
| `clilib` | `sessionlib`, `tcllib` | CLI argument parser & subcommand dispatcher |
| `pybindlib` | `sessionlib`, `nanobind` | Python module `_formalrnm` & waveform plotting helpers |

## Building for Development

```bash
cmake -S . -B build -G Ninja -DFORMALRNM_WERROR=ON
cmake --build build -j
```

Custom dependency prefixes (if system packages are unavailable):
```bash
cmake -S . -B build -G Ninja -DZ3_ROOT=/path/to/z3 -DTCL_ROOT=/path/to/tcl
```

## Running Tests

Add `-j$(nproc)` to run CTest suites in parallel. List all registered suites with `ctest --test-dir build -N`.

### All Tests
```bash
ctest --test-dir build --output-on-failure -j$(nproc)
```

### Unit Tests Only
```bash
# All C++ unit tests (ir, frontend, convert, bmc, vcd, session, tcl, cli)
ctest --test-dir build --output-on-failure -R "^unit:"

# C++ + Python unit tests
ctest --test-dir build --output-on-failure -R "^(unit:|python:)"

# Single C++ unit suite
ctest --test-dir build --output-on-failure -R "^unit: bmc$"

# Python bindings directly
PYTHONPATH=build/python python3 -m unittest discover -s src/pybindlib/unittest -v
```

### Regression Tests Only
```bash
# All regressions (C++ e2e + Tcl regressions)
ctest --test-dir build --output-on-failure -R "regression:"

# Tcl regressions only (tests/regression/*.tcl)
ctest --test-dir build --output-on-failure -R "^tcl-regression:"

# C++ e2e regressions only
ctest --test-dir build --output-on-failure -R "^regression:"

# Single Tcl regression (via CTest or directly with formalrnm)
ctest --test-dir build --output-on-failure -R "25_sar_adc"
./build/src/formalrnm tests/regression/25_sar_adc_1lsb_proof.tcl
```

### Direct Catch2 Binaries (Fast TDD Loop)
Run individual test executables with Catch2 tag or name filters:

```bash
./build/src/irlib/unittest/irlib_tests
./build/src/frontendlib/unittest/frontendlib_tests "[frontend]"
./build/src/frontendlib/unittest/frontendlib_tests "[convert]"
./build/src/proverlib/unittest/proverlib_tests "[bmc]"
./build/src/proverlib/unittest/proverlib_tests "[vcd]"
./build/src/proverlib/unittest/proverlib_tests "*counter*"
./build/src/sessionlib/unittest/sessionlib_tests "[session]~[e2e]"
./build/src/tcllib/unittest/tcllib_tests "[tcl]~[e2e]"
./build/src/clilib/unittest/clilib_tests "[cli]~[e2e]"
./build/tests/smoke_test
./build/tests/e2e_regression_tests "[uvlo]"
```

## Adding New Tests

- **C++ unit test:** Add test cases under `src/<lib>/unittest/` using Catch2 tags (`[ir]`, `[frontend]`, `[convert]`, `[bmc]`, `[vcd]`, `[session]`, `[tcl]`, `[cli]`).
- **Tcl regression test:**
  1. Place any new SV-RNM design under `tests/regression/designs/<name>.sv`.
  2. Create `tests/regression/<NN>_<name>.tcl` sourcing `common.tcl`:
     ```tcl
     source [file join [file dirname [info script]] common.tcl]

     read [file join $::designs_dir my_design.sv]
     expect_elab_ok my_design -top my_design

     expect_hold p_invariant 10
     expect_fail p_bug       10

     regression_done
     ```
  3. CMake (`tests/regression/CMakeLists.txt`) automatically discovers numbered `[0-9][0-9]_*.tcl` files and registers them as `tcl-regression: <name>`.
