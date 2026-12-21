# FormalRNM

**FormalRNM** is an open-source formal verification tool for mixed-signal designs written in **SystemVerilog Real Number Modeling (SV-RNM)**.

Instead of relying only on directed or random simulation, FormalRNM mathematically checks assertions and cover properties across all valid combinations of digital logic (`logic`) and real-valued analog signals (`real`)—such as voltages, currents, and thresholds. When a property fails, it prints a cycle-by-cycle counterexample trace and can export a VCD waveform to help you debug the exact failure.

Under the hood, FormalRNM uses **[slang](https://github.com/MikePopoloski/slang)** to parse and elaborate SystemVerilog and **[Z3](https://github.com/Z3Prover/z3)** to solve formal proofs.

## What You Can Do

- **Verify mixed-signal properties:** Write standard SystemVerilog `assert property`, `cover property`, and physical `assume` constraints over both `real` and `logic` signals.
- **Run bounded or unbounded proofs:** Check properties up to a cycle bound (BMC) or prove them for all cycles with k-induction (`--kinduction`).
- **Debug with waveforms:** View counterexample traces in the terminal or save them as `.vcd` files for GTKWave or Surfer.
- **Automate your flow:** Run one-shot CLI checks, TOML job configs, Tcl scripts (or an interactive shell), or Python scripts.

## Quick Example

Save the following hysteretic voltage monitor as `voltage_monitor.sv`:

```systemverilog
module voltage_monitor (
    input  logic clk,
    input  logic rst_n,
    input  real  vdd,
    output logic low_vdd
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n)
      low_vdd <= 1'b0;
    else if (vdd < 2.45)
      low_vdd <= 1'b1;
    else if (vdd > 2.55)
      low_vdd <= 1'b0;
  end

`ifdef FORMAL
  // Constrain the analog supply voltage to a valid operating range
  always_comb assume (vdd >= 0.0 && vdd <= 3.6);

  // PASS: once tripped, hysteresis holds low_vdd high while vdd <= 2.55 V
  p_hysteresis: assert property (
      @(posedge clk) disable iff (!rst_n)
      (low_vdd && vdd <= 2.55) |=> low_vdd
  );

  // FAIL: low_vdd can still be asserted at 2.50 V due to hysteresis
  p_clear_at_nominal: assert property (
      @(posedge clk) disable iff (!rst_n)
      (vdd >= 2.50) |-> !low_vdd
  );
`endif
endmodule
```

Run FormalRNM on it (FormalRNM automatically defines `FORMAL`):

```bash
formalrnm check voltage_monitor.sv --depth 5 --vcd cex.vcd
```

Output:

```text
[PASS] p_hysteresis (voltage_monitor.sv:21)
[FAIL] p_clear_at_nominal (voltage_monitor.sv:27) at cycle 1
cycle | clk  | rst_n | vdd   | low_vdd
------+------+-------+-------+--------
0     | 1'b0 | 1'b1  | 29/20 | 1'b0
1     | 1'b0 | 1'b1  | 5/2   | 1'b1

Wrote counterexample VCD to cex.vcd
```

In cycle 0, `vdd` drops to `1.45 V` (`29/20`), tripping `low_vdd`. In cycle 1, `vdd` returns to `2.50 V` (`5/2`), which is still inside the hysteresis band, so `low_vdd` stays high and violates `p_clear_at_nominal`.

More complete examples—including a UVLO monitor, LDO regulator, DAC ramp checker, window supervisor, and hierarchical PMIC—are available in [`examples/`](examples/).

## Building from Source

### Prerequisites

- A C++20 compiler (GCC, Clang, or MSVC)
- CMake 3.28+ (and Ninja, recommended)
- [Conan 2](https://conan.io/) (`pipx install conan`, or `pip install conan` inside a virtual environment)
- Python 3.10+ development headers (only if building Python bindings)

### Build with Conan

```bash
conan profile detect --exist-ok
conan install . -pr:h conan/profiles/release --build=missing
cmake --preset conan-release
cmake --build --preset conan-release --parallel
```

This builds `formalrnm` at `build/Release/src/formalrnm` and the Python package under `build/Release/python`.

Optional flags for `conan install`:

- `-pr:h conan/profiles/debug` — build with full debug symbols (`cmake --preset conan-debug`, binary at `build/Debug/src/formalrnm`)
- `-o with_tcl=False` — disable Tcl scripting/shell support
- `-o with_python=False` — disable Python bindings
- `-c tools.build:skip_test=True` — skip building tests

## Usage

After building, add `build/Release/src` to your `PATH` (or invoke `./build/Release/src/formalrnm` directly):

```bash
export PATH="$PWD/build/Release/src:$PATH"
```

### Command Line

```bash
# Check all properties up to depth 10 and export any counterexample to VCD
formalrnm check examples/uvlo_monitor.sv --depth 10 --vcd cex.vcd

# Prove a property for all cycles using k-induction
formalrnm check examples/uvlo_monitor.sv --kinduction --property p_hysteresis_holds

# Run a declarative TOML job configuration
formalrnm run examples/uvlo_monitor.toml --depth 20 --property p_reset_when_low
```

Run `formalrnm --help` for the full list of CLI flags.

### Tcl Scripting & Interactive Shell

Run a `.tcl` script or launch the interactive shell:

```bash
formalrnm examples/uvlo_monitor.tcl
formalrnm shell # interactive
```

Example script (`$script_dir` resolves to the directory containing the script):

```tcl
read $script_dir/uvlo_monitor.sv
elaborate -top uvlo_monitor
set_depth 10
prove -property p_reset_when_low -vcd uvlo_cex.vcd
```

Common Tcl commands (run `help` inside `formalrnm shell` for all options):

| Command | Description |
| :--- | :--- |
| `read [-define M[=V]] [-incdir D] <files...>` | Load SystemVerilog source files |
| `elaborate [-top M] [-param N=V]` | Elaborate the design with optional parameter overrides |
| `set_depth <N>` / `set_engine <bmc\|kinduction>` | Configure verification depth and engine |
| `select_property <P>` / `clear_property` | Target a single property or prove all properties |
| `prove [-depth N] [-property P] [-engine E] [-vcd F]` | Run verification and print results |
| `check_assumes` / `check_vacuity` | Check for conflicting assumptions or vacuous assertions |
| `write_vcd <file> [-property P]` | Save a counterexample trace to VCD |
| `reset` / `help` / `quit` | Reset the session, show help, or exit |

### Python

Point `PYTHONPATH` to `build/Release/python` to script verification runs and plot counterexamples directly from Python:

```bash
PYTHONPATH=build/Release/python python3 examples/sweep_uvlo.py
```

```python
import formalrnm as fr

session = fr.Session().read("examples/uvlo_monitor.sv").set_top("uvlo_monitor")
assert session.elaborate(), session.diagnostics

report = session.set_depth(10).prove()
for res in report.results:
    if res.cex:
        wf = fr.cex_to_waveforms(session.signal_names(), res.cex)
        fr.plot_cex(wf, signals=["vdd", "comp_low", "uvlo_rst_n"], save_path="cex.png")
```

## Formal Semantics & Limitations

FormalRNM models `real` signals as **exact mathematical rationals** (not IEEE-754 doubles), verifies designs under a **single synchronous global clock**, models asynchronous resets synchronously (starting cycle 0 in the reset state), rejects 4-state `X`/`Z` literals and unsupported timing constructs rather than silently coercing them, guards `$past` assertions until enough history exists, and implements strong k-induction without simple-path constraints. Linear real arithmetic (`QF_LRA`) decidability applies to constant-coefficient expressions; nonlinear real multiplication/division may yield `UNKNOWN`.

See [docs/SEMANTICS.md](docs/SEMANTICS.md) for the complete semantic specification and design choices.

## Running Tests

```bash
ctest --preset conan-release --output-on-failure -j$(nproc)
```

For contributor guidelines and advanced testing workflows, see [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## License

MIT — see [LICENSE](LICENSE).
