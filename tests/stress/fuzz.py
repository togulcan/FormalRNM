#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Stress test: random designs whose exact verdicts are known in advance.

  rtl    Random mixed-signal designs (see rtl_gen.py). Every variable must have the value computed
         by an independent interpreter in every cycle, and checks with one wrong expected value
         must fail in exactly the cycle of the wrong value.
  sva    Random assertions and covers on a fixed trace (see sva_gen.py), compared by the cycle in
         which they fail or are covered.
  many   Hundreds of instances of the same checker of which a few are violated: every single one
         must get its own verdict, for all combinations of engine, cone-of-influence reduction,
         clock mode and number of threads.

Designs depend only on kind and seed. A failing design is kept and can be rerun with
`--kind KIND --seed SEED --count 1`.
"""

import argparse
import concurrent.futures
import os
import pathlib
import random
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from rtl_gen import Design  # noqa: E402
from sva_gen import SvaDesign  # noqa: E402

RESULT = re.compile(r"^\[([A-Z]+)\] (\S+) \([^)]*\)(?: at (?:cycle|tick) (\d+))?", re.M)
HOLDS = {"PASS", "PROVEN"}


class Problem(Exception):
    pass


class Undecided(Exception):
    """The solver ran out of time, which says nothing about correctness."""


def run_formalrnm(args, path, *options):
    cmd = [args.formalrnm, "check", str(path), *options]
    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=args.timeout,
                             stdin=subprocess.DEVNULL)
    except subprocess.TimeoutExpired as ex:
        raise Undecided(f"no result after {ex.timeout} s") from ex
    if res.returncode not in (0, 1) or "Sanitizer" in res.stderr:
        raise Problem(f"exit code {res.returncode}: {res.stderr[-1500:]}")
    results = {name: (status, int(cycle) if cycle else None)
               for status, name, cycle in RESULT.findall(res.stdout)}
    return results, res.returncode


def compare(results, expected, where):
    """`expected`: property -> (kind, cycle of failure or cover, or None)."""
    wrong = []
    if missing := expected.keys() - results.keys():
        wrong.append(f"not reported: {', '.join(sorted(missing)[:5])}")
    if extra := results.keys() - expected.keys():
        wrong.append(f"unexpected: {', '.join(sorted(extra)[:5])}")
    for name in expected.keys() & results.keys():
        kind, cycle = expected[name]
        status, at = results[name]
        if status == "UNKNOWN":
            raise Undecided(f"{name} is UNKNOWN")
        if cycle is None:
            good = status in HOLDS if kind == "assert" else status == "UNREACHABLE"
        else:
            good = (status, at) == ("FAIL" if kind == "assert" else "COVERED", cycle)
        if not good:
            want = "holds/unreachable" if cycle is None else f"cycle {cycle}"
            wrong.append(f"{name}: expected {want}, got {status} at {at}")
    if wrong:
        raise Problem(f"{where}: " + "; ".join(wrong[:8]))
    return len(expected)


def check_with_icarus(args, work, path, ticks):
    """Confirms the interpreter's expected values with Icarus Verilog."""
    tb = ["module tb;", "  logic clk = 0;", "  wire all_ok, live;",
          "  dut d (.clk(clk), .all_ok(all_ok), .live(live));", "  initial begin", "    #5;",
          f"    repeat ({ticks}) begin", '      $display("OK %b %b", all_ok, live);',
          "      #5 clk = 1; #5 clk = 0; #5;", "    end", "    $finish;", "  end", "endmodule"]
    source = work / "tb.sv"
    source.write_text("`timescale 1ns/1ps\n" + path.read_text() + "\n".join(tb) + "\n")
    subprocess.run([args.iverilog, "-g2012", "-D__ICARUS__", "-s", "tb", "-o", str(work / "tb.vvp"),
                    str(source)], check=True, capture_output=True, text=True, timeout=60)
    out = subprocess.run([args.vvp, "-n", str(work / "tb.vvp")], check=True, capture_output=True,
                         text=True, timeout=60).stdout
    lines = [line for line in out.splitlines() if line.startswith("OK")]
    if lines != ["OK 1 1"] * ticks:
        raise Problem(f"Icarus disagrees with the interpreter in cycle(s) "
                      f"{[t for t, line in enumerate(lines) if line != 'OK 1 1']}")


def job_rtl(args, seed, work):
    rng = random.Random(f"rtl/{seed}")
    ticks = 6
    text, verdicts = Design(rng, ticks).build_checks()
    path = work / "design.sv"
    path.write_text(text)
    if args.iverilog:
        check_with_icarus(args, work, path, ticks)
    expected = {name: ("assert", cycle) for name, cycle in verdicts.items()}
    options = rng.choice([[], [], ["--no-coi"], ["--kinduction"], ["--jobs", "4"]])
    options += ["--depth", str(ticks), "--no-vacuity"]
    results, _ = run_formalrnm(args, path, *options)
    try:
        # A verdict covers all variables in all cycles, or a cycle with a wrong expected value.
        return compare(results, expected, " ".join(options))
    except Problem as ex:
        results, _ = run_formalrnm(args, path, "-DPER_VALUE", *options)
        wrong = [f"{n[3:]} at {c}" for n, (s, c) in results.items()
                 if n.startswith("ok_") and n != "ok_all" and s not in HOLDS]
        raise Problem(f"{ex}\n    wrong values: {', '.join(wrong[:10]) or 'none'}") from ex


def job_sva(args, seed, work):
    rng = random.Random(f"sva/{seed}")
    ticks = 10
    text, expected = SvaDesign(rng, ticks).build_checks()
    path = work / "design.sv"
    path.write_text(text)
    options = rng.choice([[], ["--no-coi"], ["--no-vacuity"], ["--jobs", "4"]])
    results, _ = run_formalrnm(args, path, "--depth", str(ticks), *options)
    return compare(results, expected, " ".join(options) or "bmc")


def job_many(args, seed, work):
    """Instances at three levels of hierarchy, all with the same label. Each compares a counter
    with a limit, so an instance fails in cycle `limit`, if that is less than the depth."""
    rng = random.Random(f"many/{seed}")
    depth, rows, cols = 6, rng.randint(4, 7), rng.randint(3, 6)
    limit = {(i, j, k): rng.choice([rng.randint(0, depth - 1), 100, 100, 100])
             for i in range(rows) for j in range(cols) for k in "ab"}
    table = ", ".join(f"8'd{limit[i, j, k]}" for i in range(rows) for j in range(cols) for k in "ab")
    path = work / "design.sv"
    path.write_text(f"""// Generated by tests/stress/fuzz.py
module checker_cell #(parameter logic [7:0] LIMIT = 0) (input logic clk, input logic [7:0] v);
  c_lim: assert property (@(posedge clk) v != LIMIT);
endmodule
module pair #(parameter logic [7:0] LA = 0, LB = 0) (input logic clk, input logic [7:0] v);
  checker_cell #(.LIMIT(LA)) a (.clk, .v);
  checker_cell #(.LIMIT(LB)) b (.clk, .v);
endmodule
module dut (input logic clk);
  localparam logic [7:0] T[0:{rows * cols * 2 - 1}] = '{{{table}}};
  logic [7:0] n;
  initial n = 8'd0;
  always @(posedge clk) n <= n == 8'd50 ? 8'd50 : n + 8'd1;
  for (genvar i = 0; i < {rows}; i++) begin : row
    for (genvar j = 0; j < {cols}; j++) begin : col
      pair #(.LA(T[2 * ({cols} * i + j)]), .LB(T[2 * ({cols} * i + j) + 1])) u (.clk, .v(n));
    end
  end
endmodule
""")
    expected = {f"row[{i}].col[{j}].u.{k}.c_lim": ("assert", lim if lim < depth else None)
                for (i, j, k), lim in limit.items()}
    total = 0
    engines = [["--engine", e] for e in ("bmc", "kinduction", "spacer")]
    # Spacer runs on one combination only; it takes as long as all others together.
    plan = [e + c + j + ["--no-vacuity"] for e in engines[:2] for c in ([], ["--no-coi"])
            for j in (["--jobs", "1"], ["--jobs", "4"])]
    plan.append(engines[2] + ["--jobs", "4", "--no-vacuity"])
    for options in plan:
        results, code = run_formalrnm(args, path, "--depth", str(depth), *options)
        total += compare(results, expected, " ".join(options))
        if code != int(any(c is not None for _, c in expected.values())):
            raise Problem(f"{' '.join(options)}: exit code {code} does not fit the verdicts")
    # With free clocks an edge can take two ticks, and only the verdicts are comparable.
    results, _ = run_formalrnm(args, path, "--multiclock", "--depth", str(2 * depth + 2),
                               "--jobs", "4", "--no-vacuity")
    total += compare({n: (s, None if s in HOLDS else 0) for n, (s, _) in results.items()},
                     {n: (k, None if c is None else 0) for n, (k, c) in expected.items()},
                     "--multiclock")
    return total


JOBS = {"rtl": job_rtl, "sva": job_sva, "many": job_many}


def run_job(args, kind, seed):
    keep = pathlib.Path(args.keep) / f"{kind}_{seed}" if args.keep else None
    with tempfile.TemporaryDirectory(prefix="formalrnm_stress_") as tmp:
        work = keep or pathlib.Path(tmp)
        work.mkdir(parents=True, exist_ok=True)
        try:
            return JOBS[kind](args, seed, work), None
        except Undecided:
            return 0, None
        except Problem as ex:
            error = str(ex)
        except subprocess.CalledProcessError as ex:
            error = f"{ex.cmd[0]}: {(ex.stderr or '')[-1500:]}"
        except subprocess.TimeoutExpired as ex:
            error = f"timeout after {ex.timeout} s"
        design = work / "design.sv"
        if design.exists():
            saved = pathlib.Path(tempfile.gettempdir()) / f"formalrnm_stress_{kind}_{seed}.sv"
            saved.write_text(design.read_text())
            error += f"\n    design: {saved}"
        return 0, error


def main():
    os.environ.pop("LD_PRELOAD", None)
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--formalrnm", default=os.environ.get("FORMALRNM", "formalrnm"))
    ap.add_argument("--kind", action="append", choices=JOBS, help="default: all")
    ap.add_argument("--seed", type=int, default=1, help="first seed")
    ap.add_argument("--count", type=int, help="designs per kind (default: 60 rtl, 80 sva, 4 many)")
    ap.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    ap.add_argument("--timeout", type=float, default=20, help="seconds per formalrnm run")
    ap.add_argument("--iverilog", help="also confirm the expected values with Icarus Verilog")
    ap.add_argument("--vvp", default="vvp")
    ap.add_argument("--keep", help="keep generated files in this directory")
    args = ap.parse_args()

    counts = {"rtl": 60, "sva": 80, "many": 4}
    plan = [(kind, seed) for kind in args.kind or JOBS
            for seed in range(args.seed, args.seed + (args.count or counts[kind]))]
    checked, failed, undecided = 0, 0, 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        futures = [(kind, seed, pool.submit(run_job, args, kind, seed)) for kind, seed in plan]
        for kind, seed, future in futures:
            n, error = future.result()
            checked += n
            undecided += not n and not error
            if error:
                failed += 1
                print(f"FAILED {kind} seed={seed}: {error}", flush=True)
    print(f"{len(plan)} designs, {checked} verdicts compared, {undecided} design(s) undecided, "
          f"{failed} design(s) failed")
    # A few designs are too hard for the solver; many would mean that something got worse.
    if undecided * 5 > len(plan) + 4:
        print("too many undecided designs")
        return 1
    return 1 if failed or not checked else 0


if __name__ == "__main__":
    sys.exit(main())
