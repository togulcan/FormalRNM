# FormalRNM

**FormalRNM** is an open-source Bounded Model Checker (BMC) for mixed-signal **SystemVerilog Real Number Modeling (SV-RNM)** in C++20, using **[slang](https://github.com/MikePopoloski/slang)** (`-DFORMAL`) as the frontend and **[Z3](https://github.com/Z3Prover/z3)** (`QF_BV` + `QF_LRA`) as the SMT backend.

## Architecture

Each library under `src/` owns its `include/` headers and `unittest/` suite:

```text
        ┌──► frontendlib (slang) ──┐
irlib ──┤                          ├──► sessionlib (TOML) ──┬──► pybindlib (nanobind)
        └──► proverlib (Z3) ───────┘                        └──► tcllib (libtcl) ──► clilib ──► formalrnm
```

## Building

**Requirements:** C++20 compiler, CMake 3.20+, Ninja (or Make), and `libz3-dev` (plus optional `tcl-dev` and `python3-dev`). `slang`, `tomlplusplus`, `nanobind`, and `Catch2` are fetched automatically if not installed.

```bash
cmake -S . -B build -G Ninja
cmake --build build -j
```

Key CMake options: `-DZ3_ROOT=<dir>`, `-DTCL_ROOT=<dir>`, `-DFORMALRNM_ENABLE_TCL=ON|OFF`, `-DFORMALRNM_BUILD_PYTHON=ON|OFF`, `-DFORMALRNM_BUILD_TESTS=ON|OFF`.

## Usage

### Tcl Scripting & Shell

Run a `.tcl` script (`formalrnm <file.tcl>`, `-f <file.tcl>`, or `run <file.tcl>`) or start the interactive REPL (`formalrnm shell` / `-i`):

```bash
formalrnm examples/uvlo_monitor.tcl
formalrnm shell
```

Example script (`$script_dir` resolves to the script's directory; configuration between `elaborate` and `prove` preserves cached elaboration):

```tcl
read $script_dir/uvlo_monitor.sv
elaborate -top uvlo_monitor
set_depth 10
prove -property p_reset_when_low -vcd uvlo_cex.vcd
```

| Command | Purpose |
| :--- | :--- |
| `read [-define M[=V]] [-incdir D] <files...>` | Stage SV sources (aliases: `analyze`, `read_sv`; Tcl I/O `read` is `::tcl::read`) |
| `elaborate [-top M] [-param N=V]` | Elaborate with `-DFORMAL` and optional `-G` parameter overrides; returns top module name |
| `set_top` / `set_param` / `add_define` / `add_include` | Update frontend options (invalidates elaboration) |
| `set_depth <N>` / `select_property <P>` / `clear_property` / `set_show_monitors <bool>` | Configure BMC without re-elaborating |
| `convert` / `dump_ir` | Convert AST to IR / print & return IR |
| `prove [-depth N] [-property P] [-vcd F] [-show_monitors]` | Run BMC, print traces, return `PASS` or `FAIL` |
| `write_vcd <file> [-property P]` | Export counterexample VCD (`1` if written, `0` otherwise) |
| `get_state` / `get_top` / `reset` / `help` / `quit` | Inspect or reset the session |

### CLI & TOML Jobs

```bash
formalrnm elaborate examples/uvlo_monitor.sv
formalrnm check examples/uvlo_monitor.sv --depth 10 --vcd cex.vcd
formalrnm run examples/uvlo_monitor.toml --depth 20 --property p_reset_when_low
```

Exit codes: `0` pass/ok, `1` assertion failed/unknown, `2` usage/parse/elaboration error.

### Python (`nanobind`)

```bash
PYTHONPATH=build/python python3 examples/sweep_uvlo.py
```

```python
import formalrnm as fr

s = fr.Session().read("examples/uvlo_monitor.sv").set_top("uvlo_monitor")
assert s.elaborate(), s.diagnostics
report = s.set_depth(10).prove()
for res in report.results:
    if res.cex:
        wf = fr.cex_to_waveforms(s.signal_names(), res.cex)
        fr.plot_cex(wf, signals=["vdd", "comp_low", "uvlo_rst_n"], save_path="cex.png")
```

## Testing

```bash
ctest --test-dir build --output-on-failure -j$(nproc)            # all tests
ctest --test-dir build --output-on-failure -R "^(unit:|python:)" # unit tests only
ctest --test-dir build --output-on-failure -R "regression:"      # regression tests only
```

See [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) for library boundaries, direct Catch2 TDD filters, and writing new Tcl regressions.

## License

MIT — see [LICENSE](LICENSE).
