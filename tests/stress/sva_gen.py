# SPDX-License-Identifier: MIT
"""Random concurrent assertions together with the cycle in which each fails or is covered.

The meaning is computed naively from the definition: list all matches of a sequence on a concrete
trace. An assertion attempt fails in the first cycle after which no continuation of the trace can
complete a match, which is found by assuming that everything after that cycle is true.
"""

NAMES = "abcd"


class Bool:
    def __init__(self, sv, fn):
        self.sv, self.fn = sv, fn

    def ends(self, start, value):
        return {start} if value(self, start) else set()

    is_bool = True


class Concat:
    """s0 ##[m:n] s1 ##... sk"""

    is_bool = False

    def __init__(self, parts):
        self.parts = parts  # [(lo, hi, seq)]
        text = []
        for i, (lo, hi, seq) in enumerate(parts):
            if i or hi:
                text.append(f"##{lo}" if lo == hi else f"##[{lo}:{hi}]")
            text.append(seq.sv if seq.is_bool else f"({seq.sv})")
        self.sv = " ".join(text)

    def ends(self, start, value):
        cur = {start}
        for lo, hi, seq in self.parts:
            cur = {e for s in cur for k in range(lo, hi + 1) for e in seq.ends(s + k, value)}
        return cur


class Repeat:
    is_bool = False

    def __init__(self, seq, lo, hi):
        self.seq, self.lo, self.hi = seq, lo, hi
        self.sv = f"({seq.sv})[*{lo}{'' if lo == hi else f':{hi}'}]"

    def ends(self, start, value):
        cur, out = self.seq.ends(start, value), set()
        for i in range(1, self.hi + 1):
            if i > 1:
                cur = {e for s in cur for e in self.seq.ends(s + 1, value)}
            if i >= self.lo:
                out |= cur
        return out


class Or:
    is_bool = False

    def __init__(self, a, b):
        self.a, self.b = a, b
        self.sv = f"(({a.sv}) or ({b.sv}))"

    def ends(self, start, value):
        return self.a.ends(start, value) | self.b.ends(start, value)


class SvaDesign:
    def __init__(self, rng, ticks, count=14):
        self.rng, self.ticks = rng, ticks
        self.bits = {n: [rng.random() < 0.7 for _ in range(ticks)] for n in NAMES}
        self.bits["g"] = [rng.random() < 0.7 for _ in range(ticks)]
        self.bits["dis"] = [rng.random() < 0.12 for _ in range(ticks)]
        self.named = []
        self.count = count

    # --- generation ---

    def boolean(self):
        rng = self.rng
        x, y = rng.choice(NAMES), rng.choice(NAMES)
        kind = rng.choice(["var"] * 3 + ["not", "and", "or", "xor"])
        return {
            "var": Bool(x, lambda t: t[x]),
            "not": Bool(f"!{x}", lambda t: not t[x]),
            "and": Bool(f"({x} && {y})", lambda t: t[x] and t[y]),
            "or": Bool(f"({x} || !{y})", lambda t: t[x] or not t[y]),
            "xor": Bool(f"({x} != {y})", lambda t: t[x] != t[y]),
        }[kind]

    def delay(self, ranged=True):
        lo = self.rng.choice([0, 1, 1, 1, 2, 3])
        return lo, lo + (self.rng.randint(1, 2) if ranged and self.rng.random() < 0.3 else 0)

    def sequence(self, d):
        """Any supported sequence, as in an antecedent or a cover."""
        rng = self.rng
        kind = rng.choice(["bool", "concat", "concat", "repeat", "or"]) if d > 0 else "bool"
        if kind == "concat":
            seq = Concat([(0, 0, self.sequence(d - 1))] +
                         [(*self.delay(), self.sequence(d - 1)) for _ in range(rng.randint(1, 2))])
        elif kind == "repeat":
            lo = rng.randint(1, 3)
            seq = Repeat(self.sequence(d - 1), lo, lo + rng.choice([0, 0, 1, 2]))
        elif kind == "or":
            seq = Or(self.sequence(d - 1), self.sequence(d - 1))
        else:
            seq = self.boolean()
        return self.maybe_named(seq)

    def consequent(self, d, last=True):
        """Only the last step may have a ranged delay."""
        rng = self.rng
        kind = rng.choice(["bool", "concat", "concat", "repeat"]) if d > 0 else "bool"
        if kind == "concat":
            n = rng.randint(1, 2)
            parts = [(*self.delay(False), self.consequent(d - 1, False)) if i else
                     (0, 0, self.consequent(d - 1, False)) for i in range(n)]
            if last:
                parts.append((*self.delay(), self.boolean()))
            else:
                parts.append((*self.delay(False), self.consequent(d - 1, False)))
            seq = Concat(parts)
        elif kind == "repeat":
            n = rng.randint(1, 3)
            seq = Repeat(self.consequent(d - 1, False), n, n)
        else:
            seq = self.boolean()
        return self.maybe_named(seq)

    def maybe_named(self, seq):
        if self.rng.random() < 0.15:
            name = f"s_{len(self.named)}"
            self.named.append((name, seq.sv))
            seq.sv = name
        return seq

    # --- meaning ---

    def value(self, horizon):
        """Truth of a boolean at a cycle; everything after `horizon` counts as true."""
        def at(b, t):
            return t > horizon or b.fn({n: v[t] for n, v in self.bits.items()})
        return at

    def attempt_fails(self, ant, cons, overlap, start):
        """The cycle in which the attempt that begins at `start` fails, or None."""
        first = None
        for t in ant.ends(start, self.value(self.ticks - 1)) if ant else {start}:
            if t >= self.ticks:
                continue
            u = t if overlap else t + 1
            for e in range(u, self.ticks):
                if not cons.ends(u, self.value(e)):
                    first = e if first is None else min(first, e)
                    break
        return first

    def cancelled(self, start, end, disable):
        return disable and any(self.bits["dis"][start:end + 1])

    def first_failure(self, ant, cons, overlap, disable, guard):
        fails = []
        for s in range(self.ticks):
            if guard and not self.bits["g"][s]:
                continue
            e = self.attempt_fails(ant, cons, overlap, s)
            if e is not None and not self.cancelled(s, e, disable):
                fails.append(e)
        return min(fails, default=None)

    def first_cover(self, seq, disable, guard):
        hits = []
        for s in range(self.ticks):
            if guard and not self.bits["g"][s]:
                continue
            hits += [e for e in seq.ends(s, self.value(self.ticks - 1))
                     if e < self.ticks and not self.cancelled(s, e, disable)]
        return min(hits, default=None)

    # --- output ---

    def build_checks(self):
        rng = self.rng
        props, verdicts = [], {}
        for i in range(self.count):
            disable, guard = rng.random() < 0.4, rng.random() < 0.2
            clause = "disable iff (dis) " if disable else ""
            if rng.random() < 0.3:
                seq, name, kw = self.sequence(3), f"c{i}", "cover"
                body = seq.sv
                verdicts[name] = ("cover", self.first_cover(seq, disable, guard))
            else:
                ant = self.sequence(2) if rng.random() < 0.8 else None
                cons, overlap = self.consequent(2), ant is None or rng.random() < 0.5
                name, kw = f"p{i}", "assert"
                body = f"{ant.sv} {'|->' if overlap else '|=>'} {cons.sv}" if ant else cons.sv
                verdicts[name] = ("assert",
                                  self.first_failure(ant, cons, overlap, disable, guard))
            if rng.random() < 0.2:
                props += [f"property pr_{i};", f"  @(posedge clk) {clause}{body};", "endproperty"]
                text = f"{name}: {kw} property (pr_{i});"
            else:
                text = f"{name}: {kw} property (@(posedge clk) {clause}{body});"
            props.append(f"always @(posedge clk) if (g) {text}" if guard else text)
        case = []
        for t in range(self.ticks):
            row = " ".join(f"{n} = 1'b{int(v[t])};" for n, v in self.bits.items())
            case.append(f"      8'd{t}: begin {row} end")
        # After the trace everything is true, but the depth ends there.
        rest = " ".join(f"{n} = 1'b1;" for n in self.bits)
        lines = ["// Generated by tests/stress/fuzz.py", "module dut (input logic clk);",
                 "  logic [7:0] n;", "  initial n = 8'd0;",
                 "  always @(posedge clk) n <= n + 8'd1;",
                 *(f"  logic {n};" for n in self.bits), "  always_comb", "    case (n)", *case,
                 f"      default: begin {rest} end", "    endcase"]
        for name, body in self.named:
            lines += [f"  sequence {name};", f"    {body};", "  endsequence"]
        lines += ["  " + p for p in props] + ["endmodule", ""]
        return "\n".join(lines), verdicts
