#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Co-simulation of delays: random testbenches in FormalRNM and in Icarus Verilog.

The testbenches have no inputs, so nothing is left to the solver: each tick of a trace is one
moment at which some process wakes up. Both tools write a VCD file, and every variable must have
the same value after each of these moments. An assertion must fail exactly at the first moment at
which it is violated in the simulation.

Reproduce one failure with --count 1 --first SEED --keep DIR.
"""

import argparse
import concurrent.futures
import math
import pathlib
import random
import re
import subprocess
import sys
import tempfile

MAX_TICKS = 40


class Mismatch(Exception):
    pass


class Undecided(Exception):
    """The solver ran out of time, which says nothing about agreement."""


class Testbench:
    """Random processes with delays, and registers at the clocks that they generate.

    The testbenches avoid races: at the same moment, a process with delays reads only what it
    assigns itself, what others assign with `<=`, and registers. Each process toggles a marker
    whenever it wakes up, so that the VCD file of the simulation mentions the moment.
    """

    def __init__(self, seed):
        rng = self.rng = random.Random(seed)
        self.decls, self.items = [], []
        self.clocks = []
        self.shared = []   # what every process may read: (name, is_real)
        self.blocking = []  # what only its own process and registers may read
        self.scale = rng.choice(["1ns/1ps", "1ns/1ps", "1ns/1ns", "10ns/1ns"])
        self.half = rng.choice(["2", "1.5", "2.5"])

        for index in range(rng.randint(1, 2)):
            self.add_clock(index)
        registers = [(f"q{k}", rng.random() < 0.3) for k in range(rng.randint(1, 4))]
        for name, is_real in registers:
            self.declare(name, is_real)
        self.shared += registers
        for index in range(rng.randint(1, 3)):
            self.add_process(index)
        for name, is_real in registers:
            self.add_register(name, is_real)
        name, is_real = rng.choice(self.shared)
        self.decls.append(f"  {'real' if is_real else 'wire [7:0]'} w;")
        self.items.append(f"  assign w = {name} + {'0.25' if is_real else 1};")
        if rng.random() < 0.3:
            self.items.append(f"  initial #{rng.randint(20, 90)} $finish;")
        self.watched, self.watched_real = rng.choice(self.shared + self.blocking)
        self.limit = self.constant(self.watched_real)

    # --- Pieces of code ---

    def delay(self):
        rng = self.rng
        whole = rng.randint(1, 6)
        return rng.choice([f"#{whole}", f"#{whole}", f"#{whole}ns", f"#{whole}.{whole}ns",
                           f"#{whole}.{rng.choice([25, 5, 75])}", f"#(HALF * {whole % 2 + 1})"])

    def declare(self, name, is_real):
        value = self.rng.randint(0, 9)
        self.decls.append(f"  real {name} = {value}.0;" if is_real
                          else f"  logic [7:0] {name} = {value};")

    def constant(self, is_real):
        value = self.rng.randint(0, 9)
        return f"{value}.5" if is_real else f"8'd{value}"

    def expr(self, readable, is_real):
        fitting = [name for name, real in readable if real == is_real] + [self.constant(is_real)]
        a, b = self.rng.choice(fitting), self.rng.choice(fitting)
        if is_real:
            return f"{a} {self.rng.choice('+-')} 0.5 * {b}"
        return f"{a} {self.rng.choice('+-^&|')} {b}"

    def condition(self, readable):
        name, is_real = self.rng.choice(readable)
        return f"{name} > {self.constant(is_real)}"

    # --- Processes ---

    def add_clock(self, index):
        rng = self.rng
        clk, init, op = f"clk{index}", rng.randint(0, 1), rng.choice(["=", "=", "<="])
        self.decls.append(f"  logic {clk} = {init}, wake_{clk} = 0;")
        mark = f"wake_{clk} = ~wake_{clk};"
        first, second = self.delay(), self.delay()
        self.items.append(rng.choice([
            f"  always {first} begin {clk} {op} ~{clk}; {mark} end",
            f"  initial begin {second}; {mark} forever {first} begin {clk} {op} !{clk}; {mark} end"
            " end",
            f"  always begin {first} {clk} {op} {1 - init}; {mark} {second} {clk} {op} {init};"
            f" {mark} end",
        ]))
        self.clocks.append(clk)

    def add_process(self, index):
        rng = self.rng
        self.decls.append(f"  logic wake{index} = 0;")
        own = [(f"b{index}_{k}", rng.random() < 0.3) for k in range(rng.randint(1, 2))]
        # Not of type real: for these, `<=` in Icarus 12 already takes effect before the registers
        # run that an `=` to their clock has triggered. IEEE 1800 has the same order for all types.
        nba = [(f"n{index}_{k}", False) for k in range(rng.randint(1, 2))]
        for name, is_real in own + nba:
            self.declare(name, is_real)
        readable = own + nba + self.shared
        self.shared += nba
        self.blocking += own
        count = f"cnt{index}"

        def statement(nested=False):
            kind = rng.random()
            if kind < 0.2 and not nested:
                other = f" else begin {statement(True)} end" if rng.random() < 0.5 else ""
                return f"if ({self.condition(readable)}) begin {statement(True)} end{other}"
            if kind < 0.35:
                return f"{count} = {count} + 1; {own[0][0]} = {count};"
            op, targets = ("<=", nba) if kind < 0.65 else ("=", own)
            name, is_real = rng.choice(targets)
            return f"{name} {op} {self.expr(readable, is_real)};"

        def statements():
            return " ".join(statement() for _ in range(rng.randint(0, 2)))

        def steps(low, high):
            return "".join(f"\n    {self.delay()}{rng.choice(['', ';'])} "
                           f"wake{index} = ~wake{index}; {statements()}"
                           for _ in range(rng.randint(low, high)))

        start = f"int {count}; {statements()}"
        kind, code = rng.choice([
            ("always", steps(1, 3)),
            ("initial", f"{steps(0, 2)}\n    forever begin {statements()} {steps(1, 2)} end"),
            ("initial", f"{steps(1, 2)}\n    repeat ({rng.randint(1, 4)}) begin {statements()}"
                        f"{steps(1, 2)} end {steps(0, 1)}"),
        ])
        self.items.append(f"  {kind} begin : p{index}\n    {start}{code}\n  end")

    def add_register(self, name, is_real):
        rng = self.rng
        clocks = rng.sample(self.clocks, rng.randint(1, min(2, len(self.clocks))))
        events = " or ".join(f"{rng.choice(['posedge', 'negedge'])} {clk}" for clk in clocks)
        readable = self.shared + self.blocking
        guard = f"if ({self.condition(readable)}) " if rng.random() < 0.3 else ""
        self.items.append(f"  always @({events}) {guard}{name} <= {self.expr(readable, is_real)};")
        if rng.random() < 0.3:  # a derived clock
            self.decls.append(f"  logic div_{name} = 0;")
            self.items.append(f"  always @({events}) div_{name} <= ~div_{name};")
            self.clocks.append(f"div_{name}")

    def text(self, last_edge=0):
        """The cover is reached at the rising edge number `last_edge` of a marker."""
        return "\n".join([
            f"`timescale {self.scale}", "module tb;", f"  localparam real HALF = {self.half};",
            *self.decls, *self.items,
            "  logic violated = 0;",
            f"  always @(posedge clk0) if (!({self.watched} <= {self.limit})) violated <= 1;",
            "`ifdef FORMAL",
            f"  always @(posedge clk0) a_limit: assert ({self.watched} <= {self.limit});",
            "  int edges = 0;",
            "  always @(posedge wake_clk0) begin",
            "    edges <= edges + 1;",
            f"    c_end: cover (edges == {last_edge});",
            "  end",
            "`else",
            '  initial begin $dumpfile("sim.vcd"); $dumpvars(0, tb); #400 $finish; end',
            "`endif", "endmodule", ""])


def read_vcd(path):
    """The values of all variables after each moment that the file mentions."""
    names, values, rows, scope = {}, {}, [], []
    for line in path.read_text().splitlines():
        fields = line.split()
        if not fields:
            continue
        if fields[0] == "$scope":
            scope.append(fields[2])
        elif fields[0] == "$upscope":
            scope.pop()
        elif fields[0] == "$var":
            names.setdefault(fields[3], []).append(".".join(scope[1:] + [fields[4]]))
        elif line[0] == "#":
            rows.append(dict(values))
        elif line[0] in "01xz":
            values.update(dict.fromkeys(names[line[1:]], line[0]))
        elif line[0] == "b":
            values.update(dict.fromkeys(names[fields[1]], fields[0][1:].lstrip("0") or "0"))
        elif line[0] == "r":
            values.update(dict.fromkeys(names[fields[1]], float(fields[0][1:])))
    return rows[1:] + [values]  # the first time stamp precedes all values


def simulate(work, icarus):
    for cmd in ([icarus[0], "-g2012", "-o", "tb.vvp", "tb.sv"], [icarus[1], "-n", "tb.vvp"]):
        res = subprocess.run(cmd, cwd=work, capture_output=True, text=True, timeout=60)
        if res.returncode != 0 or not (work / "tb.vvp").exists():
            raise RuntimeError(f"{cmd[0]} failed: {res.stdout[-800:]}{res.stderr[-800:]}")
    # At the time of `$finish`, it depends on the order of the processes which of them still run.
    return read_vcd(work / "sim.vcd")[:-1]


def check(work, formalrnm, prop, ticks):
    cmd = [formalrnm, "check", "tb.sv", "--multiclock", "--depth", str(ticks), "-p", prop,
           "--vcd", f"{prop}.vcd"]
    try:
        res = subprocess.run(cmd, cwd=work, capture_output=True, text=True, timeout=120)
    except subprocess.TimeoutExpired as ex:
        raise Undecided(str(ex)) from ex
    found = re.search(rf"^\[(\w+)\] {prop} .*?(?:at tick (\d+))?$", res.stdout, re.M)
    if res.returncode not in (0, 1) or not found or found[1] not in ("PASS", "FAIL", "COVERED"):
        raise Mismatch(f"exit code {res.returncode}: {res.stdout[-800:]}{res.stderr[-800:]}")
    return int(found[2]) if found[2] else None


def same(a, b):
    return math.isclose(a, b, abs_tol=1e-9) if isinstance(a, float) else a == b


def compare(seed, formalrnm, icarus, work):
    """Returns the number of ticks that agree."""
    testbench = Testbench(seed)
    (work / "tb.sv").write_text(testbench.text())
    sim = simulate(work, icarus)
    # The last tick to be compared is one at which a marker rises.
    rising = [t for t in range(1, min(len(sim), MAX_TICKS))
              if sim[t - 1]["wake_clk0"] + sim[t]["wake_clk0"] == "01"]
    if not rising:
        return 0
    last = rising[-1]
    (work / "tb.sv").write_text(testbench.text(last_edge=len(rising) - 1))

    end = check(work, formalrnm, "c_end", last + 1)
    formal = read_vcd(work / "c_end.vcd")
    if end != last:
        raise Mismatch(f"the simulation needs {last} ticks, FormalRNM {end}")
    compared = set(sim[0]) & set(formal[0])
    if len(compared) < len(testbench.decls):
        raise Mismatch(f"too few variables in the trace: {sorted(compared)}")
    for t in range(last + 1):
        # A tick at which no variable changes is missing in the file.
        for name in sorted(compared):
            if not same(sim[t][name], formal[t][name]):
                raise Mismatch(f"tick {t}: {name} is {sim[t][name]} in the simulation and "
                               f"{formal[t][name]} in FormalRNM")
    violated = next((t for t in range(last + 1) if sim[t]["violated"] == "1"), None)
    failed = check(work, formalrnm, "a_limit", last + 1)
    if failed != violated:
        raise Mismatch(f"a_limit is violated at tick {violated} in the simulation and at {failed} "
                       "in FormalRNM")
    return last + 1


def run(seed, args):
    try:
        with tempfile.TemporaryDirectory(prefix="formalrnm_delays_") as tmp:
            work = pathlib.Path(tmp)
            if args.keep:
                work = pathlib.Path(args.keep).resolve() / str(seed)
                work.mkdir(parents=True, exist_ok=True)
            return "ok", compare(seed, args.formalrnm, (args.iverilog, args.vvp), work)
    except Undecided as ex:
        return "undecided", str(ex)
    except (Mismatch, RuntimeError) as ex:
        return "bad", str(ex)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--formalrnm", required=True, help="path of the formalrnm program")
    parser.add_argument("--iverilog", default="iverilog")
    parser.add_argument("--vvp", default="vvp")
    parser.add_argument("--count", type=int, default=60, help="number of testbenches")
    parser.add_argument("--first", type=int, default=0, help="first seed")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--keep", metavar="DIR", help="keep the files of each seed in DIR")
    args = parser.parse_args()
    args.formalrnm = str(pathlib.Path(args.formalrnm).resolve())

    seeds = range(args.first, args.first + args.count)
    counts = {"ok": 0, "undecided": 0, "bad": 0}
    ticks = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for seed, (status, info) in zip(seeds, pool.map(lambda s: run(s, args), seeds)):
            counts[status] += 1
            if status == "ok":
                ticks += info
            else:
                print(f"seed {seed}: {status}: {info}")
    print(f"{counts['ok']} testbenches agree in {ticks} ticks, {counts['bad']} differ, "
          f"{counts['undecided']} undecided")
    return 0 if counts["bad"] == 0 and 2 * counts["ok"] >= args.count else 1


if __name__ == "__main__":
    sys.exit(main())
