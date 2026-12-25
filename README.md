# FormalRNM

**FormalRNM** is an open-source formal verification tool for mixed-signal designs written in **SystemVerilog Real Number Modeling (SV-RNM)**.

Instead of relying only on directed or random simulation, FormalRNM mathematically checks assertions and cover properties across all valid combinations of digital logic (`logic`) and real-valued analog signals (`real`)—such as voltages, currents, and thresholds. When a property fails, it prints a cycle-by-cycle counterexample trace and can export a VCD waveform to help you debug the exact failure.

Under the hood, FormalRNM uses **[slang](https://github.com/MikePopoloski/slang)** to parse and elaborate SystemVerilog and **[Z3](https://github.com/Z3Prover/z3)** to solve formal proofs.

## What You Can Do

- **Verify mixed-signal properties:** Write standard SystemVerilog `assert property`, `cover property`, and physical `assume` constraints over both `real` and `logic` signals.
- **Run bounded or unbounded proofs:** Check properties up to a cycle bound (BMC) or prove them for all cycles with k-induction (`--kinduction`) or Spacer/IC3 (`--engine spacer`).
- **Handle more than one clock:** Verify clock-domain crossings, divided clocks, and event-driven models such as `always @(posedge comp_out)` with `--multiclock`.
- **Handle delays:** Clock generators such as `always #5 clk = ~clk;` work in every mode. With `--multiclock`, constant `#` delays in `always` and `initial` blocks are modelled exactly.
- **Debug with waveforms:** Save counterexample traces as `.vcd` files for GTKWave or Surfer, or print them in the terminal with `--show-trace`.
- **Recognise rounding effects:** Proofs use exact numbers, while simulators round. Every trace is replayed with 64-bit floating-point numbers, and a warning tells you if the failure disappears.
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
formalrnm check voltage_monitor.sv --depth 5 --show-trace --vcd cex.vcd
```

Output:

```text
[PASS] p_hysteresis (voltage_monitor.sv:21)
[FAIL] p_clear_at_nominal (voltage_monitor.sv:27) at cycle 1
cycle | rst_n | vdd  | low_vdd
------+-------+------+--------
0     | 1'b1  | 1.45 | 1'b0
1     | 1'b1  | 2.5  | 1'b1

Wrote counterexample VCD to cex.vcd
```

Each row shows the values just before one rising edge of `clk`, so the table has no `clk` column; the VCD file shows the clock toggling. In cycle 0, `vdd` is `1.45 V`, so `low_vdd` trips at the clock edge that ends the cycle. In cycle 1, `vdd` is back at `2.5 V`, but `low_vdd` is still high, which violates `p_clear_at_nominal`.

More complete examples—including a UVLO monitor, LDO regulator, DAC ramp checker, window supervisor, and hierarchical PMIC—are available in [`examples/`](examples/).

## Verified on Real Designs

FormalRNM is tested on published designs of other projects, not only on its own examples. The design files are unmodified; properties are attached to them with `bind`. Each folder has the checkers, the origin of the sources, and a script that reproduces the results:

| Design | What is checked | Result |
| --- | --- | --- |
| [DragonPHY](tests/dragonphy/) (Stanford) — receiver datapath (16 lanes) and clock recovery loop of a high-speed link, behind a real-valued channel and ADC | Every lane recovers the transmitted bit in spite of interference and noise; phase detector range and phase steps stay within limits | Proven for all cycles |
| [OpenTitan ADC](tests/opentitan_adc/) (lowRISC) — dual-channel ADC of the Earl Grey chip | Conversion result is within 1 LSB of the input voltage; conversion protocol | Proven for all cycles |
| [OpenTitan ADC controller](tests/opentitan_adc_ctrl/) (lowRISC) — state machine, filters, and interrupts of the controller, connected to the ADC above | A wake-up filter fires only if the voltages at the pins are in its window; the controller respects the ADC's power-up time; OpenTitan's own assertions | Proven for all cycles |
| [Complete OpenTitan ADC controller](tests/opentitan_adc_ctrl_ip/) (lowRISC) — the same controller with its bus interface, 32 registers, and 26 clock crossings (13,000 lines) | A filter fires only if the voltage at the pin is in the window that software wrote over the bus; the clock crossings work for unrelated clocks; the bus protocol; OpenTitan's own assertions | Proven for all cycles; the complete controller runs with one clock, the clock crossings also with two |
| [SAR ADC](tests/sar_adc/) — 8 bits, with a capacitor DAC model | Output code is within 1 LSB of the sampled voltage | Holds for one full conversion (28 clock ticks) |

Each design also has a check that must fail, such as a receiver with too much noise or a power-up time that is too short, so that a tool that accepts everything would be noticed. The proofs hold for the assumptions stated in the checkers.

```bash
formalrnm tests/opentitan_adc/verify.tcl
```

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

This builds `formalrnm` at `build/Release/src/formalrnm` and the Python package under `build/Release/python`. The first `cmake --preset` also downloads and builds Z3, which takes several minutes.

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

# Search for an invariant if k-induction is inconclusive
formalrnm check examples/uvlo_monitor.sv --engine spacer

# Multiple or derived clocks, and events on analog comparators
formalrnm check tests/regression/designs/multiclock/derived_clock_events.sv --multiclock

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
read_sv $script_dir/uvlo_monitor.sv
elaborate -top uvlo_monitor
set_depth 10
prove -property p_reset_when_low -vcd uvlo_cex.vcd
```

run `help` inside `formalrnm shell` for all options.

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
## Running Tests

```bash
ctest --preset conan-release --output-on-failure -j$(nproc)
```

If [Icarus Verilog](https://github.com/steveicarus/iverilog) (`iverilog`) is installed when CMake configures the project, the tests also compare FormalRNM with simulation.

For contributor guidelines and advanced testing workflows, see [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md). For FormalRNM's exact formal semantics and rejected SV constructs, see [docs/SEMANTICS.md](docs/SEMANTICS.md).

## License

MIT — see [LICENSE](LICENSE). The designs in `tests/dragonphy/rtl`, `tests/opentitan_adc/rtl`, `tests/opentitan_adc_ctrl/rtl`, `tests/opentitan_adc_ctrl_ip/rtl`, `tests/opentitan_adc_ctrl_ip/sva`, and `tests/sar_adc/rtl` belong to their authors and are under the Apache License 2.0, which is included in each folder.
