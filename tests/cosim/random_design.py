# SPDX-License-Identifier: MIT
"""Random SystemVerilog modules for co-simulation (see cosim.py).

Every generated design has exactly one legal simulation result. Constructs whose result depends on
the simulator's scheduling order are avoided:
  - only blocks clocked directly by `clk` read combinational signals, and none of those use `clk`;
  - a derived event depends on at most one input and one register, each read once, so it
    cannot glitch.
Known Icarus 12 deviations are avoided too: no $itor in continuous assignments.
"""

import random


class Sig:
    def __init__(self, name, kind, width=0):
        self.name, self.kind, self.width = name, kind, width  # kind: "u", "s" or "r"

    @property
    def decl(self):
        if self.kind == "r":
            return "real"
        return f"logic {'signed ' if self.kind == 's' else ''}[{self.width - 1}:0]"


class Generator:
    def __init__(self, seed, multiclock):
        self.rng = random.Random(f"random_design/{multiclock}/{seed}")
        self.mc = multiclock
        self.name = f"rnd_{'mc' if multiclock else 'sc'}_{seed}"
        self.count = 0
        self.body = []

    def new(self, prefix, kind=None):
        kind = kind or self.rng.choice("uuusssrr")
        width = 0 if kind == "r" else self.rng.choice([1, 2, 3, 4, 5, 8, 8, 13])
        self.count += 1
        return Sig(f"{prefix}{self.count}", kind, width)

    # --- Expressions ----------------------------------------------------------------------------

    def real_const(self):
        return f"{self.rng.randint(-12, 12) / 4:.2f}"

    def real(self, env, depth):
        rng = self.rng
        reals = [s.name for s in env if s.kind == "r"]
        if depth == 0:
            return rng.choice(reals) if reals and rng.random() < 0.8 else f"({self.real_const()})"
        a = self.real(env, depth - 1)
        op = rng.randrange(6)
        if op <= 1:
            return f"({a} {rng.choice('+-')} {self.real(env, depth - 1)})"
        if op == 2:
            return f"({a} * {rng.choice(['0.5', '0.25', '-0.5', '1.5'])})"
        if op == 3:
            return f"({self.cond(env, depth - 1)} ? {a} : {self.real(env, depth - 1)})"
        ints = [s.name for s in env if s.kind != "r"]
        if op == 4 and ints:
            return f"({a} + {rng.choice(ints)})"  # implicit integer-to-real conversion
        return f"(-{a})"

    def int_leaf(self, env):
        rng = self.rng
        ints = [s for s in env if s.kind != "r"]
        if not ints or rng.random() < 0.2:
            w = rng.choice([1, 3, 4, 8])
            return f"{w}'{rng.choice(['d', 'sd'])}{rng.randrange(1 << (w - 1) if w > 1 else 2)}"
        s = rng.choice(ints)
        if s.width > 2 and rng.random() < 0.25:
            lo = rng.randrange(s.width - 1)
            return f"{s.name}[{rng.randrange(lo, s.width)}:{lo}]"
        return s.name

    def integer(self, env, depth):
        rng = self.rng
        if depth == 0:
            return self.int_leaf(env)
        a, b = self.integer(env, depth - 1), self.integer(env, depth - 1)
        op = rng.randrange(13)
        if op <= 4:
            return f"({a} {rng.choice(['+', '-', '*', '&', '|', '^'])} {b})"
        if op == 5:
            return f"({rng.choice('~-')}{a})"
        if op == 6:
            return f"({a} {rng.choice(['<<', '>>', '>>>', '<<<'])} {rng.randrange(5)})"
        if op == 7:
            return f"({self.cond(env, depth - 1)} ? {a} : {b})"
        if op == 8:
            return f"{{{self.int_leaf(env)}, {self.int_leaf(env)}}}"
        if op == 9:
            return f"{rng.choice(['$signed', '$unsigned'])}({a})"
        if op == 10:
            return f"({rng.choice('&|^')}{self.int_leaf(env)})"
        if op == 11:
            return f"{{{rng.randint(2, 3)}{{{self.int_leaf(env)}}}}}"
        return f"({self.cond(env, depth - 1)})"

    def cond(self, env, depth):
        rng = self.rng
        cmp = rng.choice(["<", "<=", ">", ">=", "==", "!="])
        if any(s.kind == "r" for s in env) and rng.random() < 0.35:
            return f"({self.real(env, depth)} {cmp} {self.real(env, 0)})"
        if rng.random() < 0.25 and depth > 0:
            return f"({self.cond(env, depth - 1)} {rng.choice(['&&', '||'])} !{self.cond(env, 0)})"
        return f"({self.integer(env, depth)} {cmp} {self.integer(env, 0)})"

    def event_condition(self, src):
        """Reads `src` only once: a simulator may update two operands one after the other."""
        rng = self.rng
        cmp = rng.choice(["<", "<=", ">", ">=", "==", "!="])
        if src.kind == "r":
            return f"({src.name} {rng.choice(['<', '>='])} {self.real_const()})"
        if rng.random() < 0.3:
            return f"({rng.choice('&|^')}{src.name})"
        return f"({src.name} {cmp} {src.width}'d{rng.randrange(1 << src.width)})"

    def rhs(self, sig, env, depth=2):
        if sig.kind == "r":
            # Keeps values small enough for exact doubles.
            return f"0.5 * {self.real(env, depth)}"
        return self.integer(env, depth)

    # --- Statements -----------------------------------------------------------------------------

    def update(self, sig, env, op, indent):
        """One statement that may or may not assign `sig`."""
        rng, pad = self.rng, "  " * indent
        kind = rng.randrange(6)
        ints = [s for s in env if s.kind != "r" and s.width >= 2]
        if kind == 0:
            return [f"{pad}if {self.cond(env, 1)} {sig.name} {op} {self.rhs(sig, env)};",
                    f"{pad}else if {self.cond(env, 1)} {sig.name} {op} {self.rhs(sig, env, 1)};"]
        if kind == 1 and ints:
            sel = rng.choice(ints)
            out = [f"{pad}case ({sel.name}[1:0])"]
            for v in rng.sample(range(4), 3):
                out.append(f"{pad}  2'd{v}: {sig.name} {op} {self.rhs(sig, env, 1)};")
            return [*out, f"{pad}  default: ;", f"{pad}endcase"]
        if kind == 2 and ints:
            sel = rng.choice(ints)
            out = [f"{pad}casez ({sel.name}[1:0])"]
            for pat in rng.sample(["?1", "1?", "00", "10"], 2):
                out.append(f"{pad}  2'b{pat}: {sig.name} {op} {self.rhs(sig, env, 1)};")
            return [*out, f"{pad}  default: ;", f"{pad}endcase"]
        if kind == 3 and sig.kind != "r" and sig.width >= 3:
            hi = rng.randrange(1, sig.width)
            return [f"{pad}{sig.name}[{hi}:{hi - 1}] {op} {self.integer(env, 1)};"]
        return [f"{pad}{sig.name} {op} {self.rhs(sig, env)};"]

    def add_wire(self, env):
        w = self.new("w")
        if self.rng.random() < 0.5:
            self.body.append(f"  assign {w.name} = {self.rhs(w, env)};")
        else:
            self.body += ["  always_comb begin", f"    {w.name} = {self.rhs(w, env, 1)};",
                          *self.update(w, env, "=", 2), "  end"]
        return w

    def reset_value(self, sig):
        if sig.kind == "r":
            return self.real_const()
        return f"{sig.width}'d{self.rng.randrange(1 << sig.width)}"

    def add_block(self, event, regs, env, async_reset):
        lines = []
        if async_reset:
            lines.append(f"  always @({event} or negedge rst_n)")
            lines.append("    if (!rst_n) begin")
            lines += [f"      {r.name} <= {self.reset_value(r)};" for r in regs]
            lines.append("    end else begin")
        else:
            for r in regs:
                lines.append(f"  initial {r.name} = {self.reset_value(r)};")
            lines += [f"  always @({event})", "    begin"]
        for r in regs:
            # Two assignments to one register may pass through an intermediate value, which would
            # be a race if the register serves as a derived clock.
            for _ in range(1 if self.mc else self.rng.randint(1, 2)):
                lines += self.update(r, env, "<=", 3)
        self.body += [*lines, "    end"]

    # --- Module ---------------------------------------------------------------------------------

    def generate(self):
        rng = self.rng
        clocks = ["clk", "clk_b"] if self.mc else ["clk"]
        data = [Sig("b", "u", 1), Sig("u", "u", rng.choice([3, 4, 8])),
                Sig("s", "s", rng.choice([3, 5, 8])), Sig("v", "r")]
        blocks = [[self.new("q") for _ in range(rng.randint(1, 3))]
                  for _ in range(rng.randint(3, 5) if self.mc else rng.randint(1, 3))]
        regs = [r for block in blocks for r in block]
        wires = []
        for _ in range(rng.randint(1, 4)):
            wires.append(self.add_wire(data + regs + wires))

        events = []  # wires that serve as derived clocks
        for i, block in enumerate(blocks):
            if not self.mc:
                self.add_block("posedge clk", block, data + regs + wires, rng.random() < 0.7)
                continue
            edge = rng.choice(["posedge", "negedge"])
            earlier = [r for b in blocks[:i] for r in b]
            kind = rng.randrange(6) if i else 0
            if kind == 0:
                # `clk` starts low, so only posedge blocks see no edge before the first tick.
                has_reset = edge == "negedge" or rng.random() < 0.7
                self.add_block(f"{edge} {rng.choice(clocks)}", block, data + regs + wires, has_reset)
                continue
            ev = Sig(f"ev{i}", "u", 1)
            src = rng.choice(earlier)
            cond = self.event_condition(src)
            if kind == 1:
                expr = cond
            elif kind == 2:
                expr = f"clk & {cond}"
            elif kind == 3:
                expr = f"(v > {self.real_const()}) ^ {cond}"
            elif kind == 4:
                expr = f"(v > {self.real_const()})"
            else:
                events.append(None)
                self.add_block(rng.choice(["b", "u", "v", src.name]), block, data + regs, True)
                continue
            events.append(ev)
            self.body.append(f"  assign {ev.name} = {expr};")
            self.add_block(f"{edge} {ev.name}", block, data + regs, True)

        outs = regs + wires + [e for e in events if e]
        ports = [f"    input  logic {c}" for c in clocks] + ["    input  logic rst_n"]
        ports += [f"    input  {s.decl} {s.name}" for s in data]
        ports += [f"    output {s.decl} {s.name}" for s in outs]
        return "\n".join([f"module {self.name} (", ",\n".join(ports), ");", *self.body,
                          "endmodule", ""])
