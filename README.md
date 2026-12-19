# FormalRNM

**FormalRNM** is an open-source Bounded Model Checker (BMC) for mixed-signal **SystemVerilog Real Number Modeling (SV-RNM)**, written in modern C++20.

It combines:
- **[slang](https://github.com/MikePopoloski/slang)** (`slang::slang`) as an IEEE 1800 SystemVerilog frontend (preprocessing, parsing, elaboration with `-DFORMAL`).
- **[Z3](https://github.com/Z3Prover/z3)** (`z3++`) as the SMT backend—encoding digital RTL as Bit-Vectors (`QF_BV`) and analog `real` signals as Mathematical Reals (`QF_LRA`), connected through exact domain-bridge operators (`$itor`, `$rtoi`, comparators).

## Architecture

FormalRNM is organized as a clean four-stage pipeline:

```text
  .sv sources (-DFORMAL)
          │
          ▼
  ┌───────────────────┐
  │  1. Frontend      │  slang::driver::Driver -> elaborated AST
  │  (frontend.{h,c}) │
  └─────────┬─────────┘
            ▼
  ┌───────────────────┐
  │  2. Lowering      │  ASTVisitor -> flat mixed-domain ir::TransitionSystem
  │  (ir.h, lower.*)  │  (BitVec + Real signals, next-state, init, assume/assert)
  └─────────┬─────────┘
            ▼
  ┌───────────────────┐
  │  3. BMC Engine    │  Unroll k cycles in Z3 (bv_const + real_const)
  │  (bmc.{h,c})      │  Check properties -> PASS (UNSAT) / FAIL (SAT + CEX)
  └─────────┬─────────┘
            ▼
  ┌───────────────────┐
  │  4. Trace & CLI   │  Cycle-by-cycle counterexample table + optional VCD dump
  │  (vcd.*, main.c)  │
  └───────────────────┘
```

### Repository Layout

```text
FormalRNM/
├── CMakeLists.txt
├── cmake/
│   └── FindZ3Lib.cmake          # Locates Z3 via CMake config or Z3_ROOT
├── include/formalrnm/
│   ├── frontend.hpp             # slang elaboration wrapper (-DFORMAL)
│   ├── ir.hpp                   # Mixed-domain transition system IR (BitVec + Real)
│   ├── lower.hpp                # slang AST -> IR lowering interface
│   ├── bmc.hpp                  # Z3 bounded model checker interface
│   └── vcd.hpp                  # Counterexample VCD writer interface
├── src/
│   ├── frontend.cpp
│   ├── ir.cpp
│   ├── lower.cpp                # (Phase 1 implementation)
│   ├── bmc.cpp                  # (Phase 1 implementation)
│   ├── vcd.cpp                  # (Phase 1 implementation)
│   └── main.cpp                 # CLI entry point
├── examples/
│   └── uvlo_monitor.sv          # Mixed-signal UVLO comparator + deglitcher benchmark
├── tests/
│   ├── CMakeLists.txt
│   ├── smoke_test.cpp           # slang + Z3 toolchain smoke test
│   └── data/smoke.sv
└── .github/workflows/ci.yml
```

## Prerequisites

- **C++20 compiler** (GCC 11+, Clang 14+, or MSVC 19.30+)
- **CMake 3.20+** and **Ninja** (or Make)
- **Z3 development libraries** (e.g., `sudo apt-get install libz3-dev` on Ubuntu/Debian, `brew install z3` on macOS, or set `-DZ3_ROOT=...`)
- `slang` and `Catch2` are fetched automatically via CMake `FetchContent` if not already installed.

## Building

```bash
cmake -S . -B build -G Ninja
cmake --build build -j
ctest --test-dir build --output-on-failure
```

If Z3 is installed in a non-standard prefix (such as a Python `z3-solver` wheel), pass `-DZ3_ROOT=/path/to/z3`.

## Quickstart (Target CLI)

```bash
formalrnm check examples/uvlo_monitor.sv --depth 10
formalrnm check examples/uvlo_monitor.sv --depth 10 --vcd cex.vcd
```

## License

MIT — see [LICENSE](LICENSE).
