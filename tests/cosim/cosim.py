#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Co-simulation: FormalRNM semantics vs. Icarus Verilog.

For each design, random stimulus is simulated in Icarus while recording every known (non-X)
top-level output. A wrapper then constrains FormalRNM to the same stimulus and asserts the same
outputs, so a PASS means both tools agree on that run. A cover at the last tick guards against
vacuous agreement.

Single-clock mode:  one tick is one cycle; outputs are compared just before each clock edge.
Multi-clock mode:   one tick is one input change; outputs are compared after it has settled.
                    Only one input changes per tick, since simultaneous changes are a race.

Assertions and assumptions inside the designs are disabled; only the RTL/RNM code is compared.

With --random N, the designs are generated (random_design.py). Reproduce one failure with
--random 1 --first-random SEED --keep DIR.
"""

import argparse
import concurrent.futures
import dataclasses
import multiprocessing
import os
import pathlib
import random
import re
import subprocess
import sys
import tempfile
from decimal import Decimal

import formalrnm as fr
import random_design

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
CLOCK = re.compile(r"^(clk|clock)(_[ab])?$")
RESET = re.compile(r"^a?(rst|reset|por)(_[ab])?(_?n)?$")


@dataclasses.dataclass
class Port:
    name: str
    width: int  # 0 for real
    signed: bool

    @property
    def decl(self):
        if self.width == 0:
            return "real"
        return f"logic {'signed ' if self.signed else ''}[{self.width - 1}:0]"


class Mismatch(Exception):
    pass


class Undecided(Exception):
    """The solver hit its time limit, which says nothing about agreement."""


def load(path, multiclock):
    """Returns (source without FORMAL, top name, inputs, outputs)."""
    source = "`undef FORMAL\n" + path.read_text()
    s = fr.Session().read(str(path))
    if multiclock:
        s.set_multiclock(True)
    if not s.elaborate():
        raise RuntimeError(s.diagnostics)
    s.convert()
    ins, outs = [], []
    for sig in s.signals():
        if not sig.is_top_port:
            continue
        if not re.fullmatch(r"\w+", sig.name):
            return None  # aggregate port
        port = Port(sig.name, 0 if sig.sort.is_real else sig.sort.width, sig.sort.is_signed)
        (ins if sig.kind == fr.SignalKind.INPUT else outs).append(port)
    top = re.findall(r"^module (\w+)", source, re.M)[-1]  # repository convention: top comes last
    return source, top, ins, outs


def rand_value(rng, port, prev):
    if port.width == 0:
        # Multiples of 1/64 are exact in binary, so both tools see the same number.
        return Decimal(rng.randint(-64, 256)) / 64
    if port.width == 1 and prev is not None:
        return 1 - prev if rng.random() < 0.4 else prev
    if rng.random() < 0.25:
        return rng.choice([0, 1, (1 << port.width) - 1, 1 << (port.width - 1)])
    return rng.getrandbits(port.width)


def literal(port, value):
    if port.width == 0:
        return f"({value:f})" if "." in f"{value:f}" else f"({value:f}.0)"
    return f"{port.width}'b{value:0{port.width}b}"


def is_active_low(name):
    return name.endswith("n")


def make_stimulus(rng, ins, ticks, multiclock):
    rows = []
    clock = next((p for p in ins if CLOCK.match(p.name)), None)
    row = {}
    for p in ins:
        # Clocks start low: Icarus sees X->1 at time zero as a posedge.
        row[p.name] = 0 if CLOCK.match(p.name) else rand_value(rng, p, None)
        if RESET.match(p.name):
            row[p.name] = 0 if is_active_low(p.name) else 1
    rows.append(dict(row))
    for _ in range(ticks - 1):
        if multiclock:
            p = rng.choice([p for p in ins if CLOCK.match(p.name)] * 2 + ins)
            old = row[p.name]
            while row[p.name] == old:  # every tick must change something
                row[p.name] = 1 - old if p.width == 1 else rand_value(rng, p, old)
        else:
            for p in ins:
                if p is clock:
                    continue
                if RESET.match(p.name):
                    active = 0 if is_active_low(p.name) else 1
                    row[p.name] = active if rng.random() < 0.12 else 1 - active
                elif rng.random() < 0.6:
                    row[p.name] = rand_value(rng, p, row[p.name])
        rows.append(dict(row))
    return rows


def simulate(work, source, top, ins, outs, rows, multiclock, icarus):
    clock = next((p for p in ins if CLOCK.match(p.name)), None)
    resets = [p for p in ins if RESET.match(p.name)]
    tb = ["`timescale 1ns/1ps", "module cosim_tb;"]
    tb += [f"  {p.decl} {p.name};" for p in ins + outs]
    conns = ", ".join(f".{p.name}({p.name})" for p in ins + outs)
    tb += [f"  {top} dut ({conns});", "  task show; begin"]
    for p in outs:
        tb.append(f'    $display("OUT {p.name} {"%.17g" if p.width == 0 else "%b"}", {p.name});')
    tb += ['    $display("END");', "  end endtask", "  initial begin"]
    # Prelude: settle the first row with resets released, then assert them, so asynchronous
    # resets see their edge before tick 0 (which FormalRNM starts in the reset state).
    for p in ins:
        v = rows[0][p.name]
        if p in resets and not multiclock:
            v = 1 - v
        tb.append(f"    {p.name} = {literal(p, v)};")
    tb.append("    #10;")
    for t, row in enumerate(rows):
        for p in ins:
            if p is clock and not multiclock:
                continue
            if t == 0 or row[p.name] != rows[t - 1][p.name]:
                tb.append(f"    {p.name} = {literal(p, row[p.name])};")
        tb.append("    #10 show;")
        if clock and not multiclock:
            tb.append(f"    #10 {clock.name} = 1; #10 {clock.name} = 0; #10;")
    tb += ["    $finish;", "  end", "endmodule"]
    (work / "tb.sv").write_text(source + "\n" + "\n".join(tb) + "\n")
    subprocess.run([icarus[0], "-g2012", "-o", str(work / "tb.vvp"), "-s", "cosim_tb",
                    str(work / "tb.sv")], check=True, capture_output=True, text=True, timeout=60)
    out = subprocess.run([icarus[1], "-n", str(work / "tb.vvp")], check=True, capture_output=True,
                         text=True, timeout=60).stdout
    result, cur = [], {}
    for line in out.splitlines():
        if line == "END":
            result.append(cur)
            cur = {}
        elif line.startswith("OUT "):
            _, name, val = line.split()
            cur[name] = val
    assert len(result) == len(rows), out[-500:]
    return result


def write_wrapper(path, source, top, ins, outs, rows, expected, multiclock, only_tick=None):
    """Writes the wrapper and returns the number of output values it compares.

    All comparisons form a single assertion, or one per output of `only_tick` if that is given.
    """
    clock = next((p for p in ins if CLOCK.match(p.name)), None)
    tick_name = "cosim_tick" if multiclock or clock is None else clock.name
    ports = [f"input {p.decl} {p.name}" for p in ins]
    if tick_name == "cosim_tick":
        ports.append("input logic cosim_tick")
    w = [f"module cosim_wrap ({', '.join(ports)});"]
    w += [f"  {p.decl} {p.name};" for p in outs]
    conns = ", ".join(f".{p.name}({p.name})" for p in ins + outs)
    w += [f"  {top} dut ({conns});", "  logic [15:0] cosim_n;"]
    if multiclock:
        # The event also fires at tick 0, so the count starts at 0 there.
        w += ["  initial cosim_n = 16'hFFFF;",
              "  always @(cosim_tick) cosim_n <= cosim_n + 16'd1;"]
    else:
        w += ["  initial cosim_n = 16'd0;",
              f"  always @(posedge {tick_name}) cosim_n <= cosim_n + 16'd1;"]
    w += ["  logic in_ok, out_ok;", "  always_comb begin", "    in_ok = 1'b1;",
          "    out_ok = 1'b1;", "    case (cosim_n)"]
    compared = 0
    split = []
    for t, row in enumerate(rows):
        stim = [f"{p.name} == {literal(p, row[p.name])}" for p in ins if multiclock or p is not clock]
        checks = []
        for p in outs:
            val = expected[t][p.name]
            if p.width == 0:
                if not re.fullmatch(r"[-+0-9.e]+", val):
                    continue  # nan / inf
                v = Decimal(val)
                # Doubles vs. exact rationals: allow accumulated rounding only.
                tol = max(abs(v), Decimal(1)) * Decimal("1e-9")
                check = f"{p.name} >= {v - tol:.24f} && {p.name} <= {v + tol:.24f}"
            elif set(val) <= {"0", "1"}:
                check = f"{p.name} == {p.width}'b{val}"
            else:
                continue
            checks.append(check)
            if t == only_tick:
                split.append(f"  always_comb if (cosim_n == 16'd{t}) "
                             f"cosim_{p.name}: assert ({check});")
        compared += len(checks)
        w.append(f"      16'd{t}: begin")
        w.append(f"        in_ok = {' && '.join(stim) or chr(49)};")
        if checks:
            w.append(f"        out_ok = {' && '.join(checks)};")
        w.append("      end")
    w += ["      default: ;", "    endcase", "    assume (in_ok);"]
    if only_tick is None:
        w += ["    cosim_match: assert (out_ok);",
              f"    cosim_end: cover (cosim_n == 16'd{len(rows) - 1});"]
    w += ["  end", *split, "endmodule"]
    path.write_text(source + "\n" + "\n".join(w) + "\n")
    return compared


def is_generated(name):
    return name.startswith("rnd_")


def check(formalrnm, path, depth, multiclock, generated=False):
    # Generated designs may be arbitrarily hard, so give up on them early.
    call_ms, total_s = (5000, 30) if generated else (20000, 120)
    cmd = [formalrnm, "check", str(path), "--top", "cosim_wrap", "--depth", str(depth),
           "--no-vacuity", "--show-trace", "--timeout", str(call_ms)] + (["--multiclock"] if multiclock else [])
    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=total_s,
                             stdin=subprocess.DEVNULL)
    except subprocess.TimeoutExpired as ex:
        raise Undecided(f"no result after {total_s} s") from ex
    status = {n: s for s, n in re.findall(r"^\[(\w+)\] (cosim_\w+) \(", res.stdout, re.M)}
    if res.returncode == 2 or not status:
        raise RuntimeError(res.stderr[-800:] or res.stdout[-800:])
    return status, res.stdout


def prove(work, source, top, ins, outs, rows, expected, multiclock, formalrnm):
    path = work / "wrap.sv"
    compared = write_wrapper(path, source, top, ins, outs, rows, expected, multiclock)
    status, text = check(formalrnm, path, len(rows), multiclock, is_generated(top))
    if status.get("cosim_match") == "FAIL":
        t = int(re.search(r"cosim_match \(.*? at (?:cycle|tick) (\d+)", text).group(1))
        detail = work / "wrap_detail.sv"
        write_wrapper(detail, source, top, ins, outs, rows, expected, multiclock, only_tick=t)
        try:
            parts, _ = check(formalrnm, detail, t + 1, multiclock)
        except Undecided:
            parts = {}  # the mismatch stands, only its details are missing
        bad = [n.removeprefix("cosim_") for n, s in parts.items() if s != "PASS"]
        trace = text[text.index("[FAIL] cosim_match"):].split("\n\n")[0]
        raise Mismatch(f"tick {t}: Icarus has " + ", ".join(f"{n}={expected[t][n]}" for n in bad)
                       + "\n" + trace)
    if "UNKNOWN" in status.values():
        raise Undecided(f"solver limit reached: {status}")
    if status.get("cosim_match") != "PASS":
        raise Mismatch(f"no verdict: {status}")
    if status.get("cosim_end") != "COVERED":
        raise Mismatch("stimulus is not reachable in FormalRNM (last tick not covered)")
    return compared


def run_one(job):
    path, seed, ticks, multiclock, icarus, formalrnm, keep = job
    label = f"{path.stem}{' [multiclock]' if multiclock else ''} seed={seed}"
    try:
        loaded = load(path, multiclock)
        if loaded is None or not loaded[2] or not loaded[3]:
            return label, "skip", "no scalar inputs/outputs"
        source, top, ins, outs = loaded
        rng = random.Random(f"{path.stem}/{seed}")
        rows = make_stimulus(rng, ins, ticks, multiclock)
        with tempfile.TemporaryDirectory(prefix="formalrnm_cosim_") as tmp:
            work = pathlib.Path(tmp)
            if keep:
                work = pathlib.Path(keep) / f"{path.stem}_{seed}{'_mc' if multiclock else ''}"
                work.mkdir(parents=True, exist_ok=True)
            expected = simulate(work, source, top, ins, outs, rows, multiclock, icarus)
            n = prove(work, source, top, ins, outs, rows, expected, multiclock, formalrnm)
        return (label, "ok", n) if n else (label, "skip", "all outputs X in simulation")
    except Mismatch as ex:
        return label, "MISMATCH", str(ex)
    except Undecided as ex:
        # A generated design may be too hard. Those in the repository are chosen not to be.
        return label, "undecided" if is_generated(path.stem) else "ERROR", str(ex)
    except subprocess.CalledProcessError as ex:
        return label, "ERROR", (ex.stderr or "")[-800:]
    except Exception as ex:  # noqa: BLE001 - reported and counted as a failure
        return label, "ERROR", f"{type(ex).__name__}: {ex}"


def main():
    # Needed only to import the sanitizer-instrumented bindings, not by the tools started here.
    os.environ.pop("LD_PRELOAD", None)
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("designs", nargs="*", type=pathlib.Path)
    ap.add_argument("--formalrnm", default=os.environ.get("FORMALRNM", "formalrnm"))
    ap.add_argument("--iverilog", default="iverilog")
    ap.add_argument("--vvp", default="vvp")
    ap.add_argument("--multiclock", action="store_true", help="use multi-clock mode for DESIGNS")
    ap.add_argument("--seeds", type=int, default=2)
    ap.add_argument("--ticks", type=int, default=10)
    ap.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    ap.add_argument("--random", type=int, default=0, metavar="N",
                    help="run N random designs per clock mode instead of files")
    ap.add_argument("--first-random", type=int, default=1, metavar="SEED",
                    help="seed of the first random design")
    ap.add_argument("--min-compared", type=int, default=0,
                    help="fail if fewer output values were compared in total")
    ap.add_argument("--keep", help="keep generated files in this directory")
    args = ap.parse_args()

    generated = tempfile.TemporaryDirectory(prefix="formalrnm_cosim_random_")
    if args.random:
        args.seeds = 1  # the design itself is random
        plan = []
        for mc in (False, True):
            for seed in range(args.first_random, args.first_random + args.random):
                gen = random_design.Generator(seed, mc)
                path = pathlib.Path(generated.name) / f"{gen.name}.sv"
                path.write_text(gen.generate())
                plan.append((path, mc))
    elif args.designs:
        plan = [(p, args.multiclock) for p in args.designs]
    else:
        skip = {line.split("#")[0].strip() for line in (HERE / "skip.txt").read_text().splitlines()}
        repo = sorted((ROOT / "tests/regression/designs").glob("*.sv")) + \
            sorted((ROOT / "examples").glob("*.sv"))
        plan = [(p, False) for p in repo if p.stem not in skip]
        plan += [(p, False) for p in sorted((HERE / "single_clock").glob("*.sv"))]
        plan += [(p, True) for p in sorted((HERE / "multi_clock").glob("*.sv"))]
    jobs = [(p.resolve(), seed, args.ticks * (3 if mc else 1), mc, (args.iverilog, args.vvp),
             args.formalrnm, args.keep) for p, mc in plan for seed in range(1, args.seeds + 1)]

    counts = {"ok": 0, "skip": 0, "undecided": 0, "MISMATCH": 0, "ERROR": 0}
    compared = 0
    # Forked workers reuse the already loaded bindings (and any sanitizer runtime).
    fork = multiprocessing.get_context("fork")
    with concurrent.futures.ProcessPoolExecutor(args.jobs, mp_context=fork) as pool:
        for label, status, info in pool.map(run_one, jobs):
            counts[status] += 1
            if status == "ok":
                compared += info
                info = f"{info} values"
            print(f"{status:9} {label}: {info}", flush=True)
    generated.cleanup()
    print(f"\n{counts} compared={compared}")
    if counts["MISMATCH"] or counts["ERROR"] or compared < args.min_compared:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
