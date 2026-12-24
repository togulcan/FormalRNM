# SPDX-License-Identifier: MIT
"""Random mixed-signal designs together with their meaning.

Every node can print itself as SystemVerilog (`sv`) and be executed (`ev` / `run`) by the small
interpreter in this file, which shares no code with FormalRNM. Vectors are 8 bits wide and
unsigned, and reals are exact fractions, so the interpreter needs no width or rounding rules; the
language features under test are the structural ones: statements, functions, tasks, memories,
signal-valued indices, local variables, and hierarchy.
"""

from fractions import Fraction

MASK = 0xFF
DEPTH = 8  # words per memory


# Icarus 12 counts wrong bits in $countones of an expression.
COUNTING = """`ifdef __ICARUS__
function automatic int count_bits(input logic [7:0] x);
  int n;
  n = 0;
  for (int i = 0; i < 8; i++) if (x[i]) n = n + 1;
  return n;
endfunction
`define COUNTONES(x) count_bits(x)
`define ONEHOT(x) (count_bits(x) == 1)
`else
`define COUNTONES(x) $countones(x)
`define ONEHOT(x) $onehot(x)
`endif""".splitlines()


def real_literal(value):
    value = Fraction(value)
    num, den = value.numerator, value.denominator
    shift = den.bit_length() - 1
    assert den == 1 << shift  # only binary fractions occur
    digits = str(abs(num) * 5**shift).rjust(shift + 1, "0")
    text = f"{digits[:-shift]}.{digits[-shift:]}" if shift else f"{digits}.0"
    return f"(-{text})" if num < 0 else text


class E:
    """An expression: its text and a function from the variables to its value."""

    __slots__ = ("sv", "ev")

    def __init__(self, sv, ev):
        self.sv = sv
        self.ev = ev


class Return(Exception):
    pass


class Env:
    """Variables visible to a statement. Non-blocking updates are collected in `nba`."""

    def __init__(self, module, local=None):
        self.module = module
        self.local = local if local is not None else {}
        self.nba = []

    def __getitem__(self, name):
        return self.local[name] if name in self.local else self.module[name]

    def __setitem__(self, name, value):
        if name in self.local:
            self.local[name] = value
        else:
            self.module[name] = value


# --- Expressions -----------------------------------------------------------


class ExprGen:
    """Random expressions over the variables that are currently readable."""

    def __init__(self, rng, vecs, reals, mems=(), taps=(), idx=(), funcs=(), rfuncs=()):
        self.rng = rng
        self.vecs, self.reals, self.mems, self.taps = list(vecs), list(reals), list(mems), list(taps)
        self.idx = list(idx)  # loop variables
        self.funcs, self.rfuncs = list(funcs), list(rfuncs)

    def extended(self, vecs=(), reals=(), idx=()):
        return ExprGen(self.rng, self.vecs + list(vecs), self.reals + list(reals), self.mems,
                       self.taps, self.idx + list(idx), self.funcs, self.rfuncs)

    def var(self):
        name = self.rng.choice(self.vecs)
        return E(name, lambda env: env[name])

    def index(self, d):
        """A 3-bit value."""
        if self.idx and self.rng.random() < 0.5:
            name = self.rng.choice(self.idx)
            return E(name, lambda env: env[name])
        if self.rng.random() < 0.2:
            k = self.rng.randrange(DEPTH)
            return E(f"3'd{k}", lambda env: k)
        x = self.vec(d)
        return E(f"3'({x.sv})", lambda env: x.ev(env) & 7)

    def vec(self, d):
        rng = self.rng
        if d <= 0 or rng.random() < 0.15:
            if self.vecs and rng.random() < 0.8:
                return self.var()
            k = rng.choice([0, 1, 0x80, 0xFF, rng.randrange(256)])
            return E(f"8'd{k}", lambda env: k)
        kind = rng.choice(["bin"] * 4 + ["not", "shift", "mux", "mux", "mem", "bits", "part", "swap",
                                         "call", "call", "count", "idx"])
        if kind == "bin":
            a, b = self.vec(d - 1), self.vec(d - 1)
            op, fn = rng.choice([("+", lambda x, y: x + y), ("-", lambda x, y: x - y),
                                 ("&", lambda x, y: x & y), ("|", lambda x, y: x | y),
                                 ("^", lambda x, y: x ^ y)])
            return E(f"({a.sv} {op} {b.sv})", lambda env: fn(a.ev(env), b.ev(env)) & MASK)
        if kind == "not":
            a = self.vec(d - 1)
            return E(f"(~{a.sv})", lambda env: ~a.ev(env) & MASK)
        if kind == "shift":
            a, k = self.vec(d - 1), rng.randrange(9)
            if rng.random() < 0.5:
                return E(f"({a.sv} << {k})", lambda env: (a.ev(env) << k) & MASK)
            return E(f"({a.sv} >> {k})", lambda env: a.ev(env) >> k)
        if kind == "mux":
            c, a, b = self.cond(d - 1), self.vec(d - 1), self.vec(d - 1)
            return E(f"({c.sv} ? {a.sv} : {b.sv})", lambda env: (a if c.ev(env) else b).ev(env))
        if kind == "mem" and self.mems:
            m, i = rng.choice(self.mems), self.index(d - 1)
            return E(f"{m}[{i.sv}]", lambda env: env[m][i.ev(env)])
        if kind == "bits" and self.vecs:
            a, i = self.var(), self.index(d - 1)
            return E(f"{{8{{{a.sv}[{i.sv}]}}}}", lambda env: MASK * (a.ev(env) >> i.ev(env) & 1))
        if kind == "part" and self.vecs:
            a, i = self.var(), self.vec(d - 1)
            return E(f"{{4'd0, {a.sv}[2'({i.sv})+:4]}}",
                     lambda env: a.ev(env) >> (i.ev(env) & 3) & 0xF)
        if kind == "swap" and self.vecs:
            a, b = self.var(), self.var()
            return E(f"{{{a.sv}[3:0], {b.sv}[7:4]}}",
                     lambda env: (a.ev(env) & 0xF) << 4 | b.ev(env) >> 4)
        if kind == "call" and self.funcs:
            f = rng.choice(self.funcs)
            args = [self.vec(d - 1) for _ in range(2)]
            return E(f"{f.name}({args[0].sv}, {args[1].sv})",
                     lambda env: f.call(env, [a.ev(env) for a in args]))
        if kind == "count":
            a = self.vec(d - 1)
            # A plain cast would keep the sign of `int`, so that 3'(4) becomes -4.
            return E(f"{{4'd0, 4'(`COUNTONES({a.sv}))}}", lambda env: a.ev(env).bit_count())
        if kind == "idx" and self.idx:
            name = rng.choice(self.idx)
            return E(f"{{4'd0, 4'({name})}}", lambda env: env[name])
        return self.vec(d - 1)

    def cond(self, d):
        rng = self.rng
        kind = rng.choice(["cmp"] * 3 + ["real"] * 2 + ["bit", "logic", "not", "onehot"])
        if kind == "logic" and d > 0:
            a, b = self.cond(d - 1), self.cond(d - 1)
            if rng.random() < 0.5:
                return E(f"({a.sv} && {b.sv})", lambda env: a.ev(env) and b.ev(env))
            return E(f"({a.sv} || {b.sv})", lambda env: a.ev(env) or b.ev(env))
        if kind == "not" and d > 0:
            a = self.cond(d - 1)
            return E(f"(!{a.sv})", lambda env: not a.ev(env))
        if kind == "bit" and self.vecs:
            a, i = self.var(), self.index(d - 1)
            return E(f"{a.sv}[{i.sv}]", lambda env: a.ev(env) >> i.ev(env) & 1 == 1)
        if kind == "onehot":
            a = self.vec(d - 1)
            return E(f"`ONEHOT({a.sv})", lambda env: a.ev(env).bit_count() == 1)
        gen = self.real if kind == "real" else self.vec
        a, b = gen(d - 1), gen(d - 1)
        op, fn = rng.choice([("<", lambda x, y: x < y), (">=", lambda x, y: x >= y),
                             ("==", lambda x, y: x == y), ("!=", lambda x, y: x != y)])
        return E(f"({a.sv} {op} {b.sv})", lambda env: fn(a.ev(env), b.ev(env)))

    def real(self, d):
        rng = self.rng
        if d <= 0 or rng.random() < 0.2:
            if self.reals and rng.random() < 0.8:
                name = rng.choice(self.reals)
                return E(name, lambda env: env[name])
            k = Fraction(rng.randint(-256, 256), 64)
            return E(real_literal(k), lambda env: k)
        kind = rng.choice(["add", "add", "sub", "scale", "mux", "itor", "tap", "call"])
        if kind == "scale":
            a, k = self.real(d - 1), rng.choice([Fraction(1, 2), Fraction(3, 4), Fraction(-1)])
            return E(f"({real_literal(k)} * {a.sv})", lambda env: k * a.ev(env))
        if kind == "mux":
            c, a, b = self.cond(d - 1), self.real(d - 1), self.real(d - 1)
            return E(f"({c.sv} ? {a.sv} : {b.sv})", lambda env: (a if c.ev(env) else b).ev(env))
        if kind == "itor":
            a = self.vec(d - 1)
            return E(f"$itor({a.sv})", lambda env: Fraction(a.ev(env)))
        if kind == "tap" and self.taps:
            m, i = rng.choice(self.taps), self.index(d - 1)
            return E(f"{m}[{i.sv}]", lambda env: env[m][i.ev(env)])
        if kind == "call" and self.rfuncs:
            f, a, b = rng.choice(self.rfuncs), self.real(d - 1), self.vec(d - 1)
            return E(f"{f.name}({a.sv}, {b.sv})",
                     lambda env: f.call(env, [a.ev(env), b.ev(env)]))
        a, b = self.real(d - 1), self.real(d - 1)
        if kind == "sub":
            return E(f"({a.sv} - {b.sv})", lambda env: a.ev(env) - b.ev(env))
        return E(f"({a.sv} + {b.sv})", lambda env: a.ev(env) + b.ev(env))


# --- Statements ------------------------------------------------------------


class Targets:
    """Variables a block may assign; all of them with `=`, or all with `<=`."""

    def __init__(self, nba, vecs=(), reals=(), mems=(), taps=()):
        self.nba = nba
        self.vecs, self.reals, self.mems, self.taps = list(vecs), list(reals), list(mems), list(taps)


def store(env, nba, name, fn):
    """Applies `fn` to the old value of `name`, now or at the end of the time step."""
    if nba:
        env.nba.append((name, fn))
    else:
        env[name] = fn(env[name])


def set_word(i, value):
    return lambda old: old[:i] + (value,) + old[i + 1:]


class StmtGen:
    """Random statements. A statement is a pair of its lines of text and a function on an Env."""

    def __init__(self, rng, exprs, targets, tasks=(), can_return=None):
        self.rng, self.x, self.t = rng, exprs, targets
        self.tasks = list(tasks)
        self.can_return = can_return  # a function returning an expression, inside functions

    def nested(self, exprs=None, extra_targets=None):
        gen = StmtGen(self.rng, exprs or self.x, extra_targets or self.t, self.tasks,
                      self.can_return)
        return gen

    def fresh(self, prefix):
        # Unique within a design; kept in the design's random generator, which all parts share.
        self.rng.names = getattr(self.rng, "names", 0) + 1
        return f"{prefix}{self.rng.names}"

    def block(self, n, d):
        parts = [self.stmt(d) for _ in range(n)]

        def run(env):
            for _, fn in parts:
                fn(env)

        return [line for lines, _ in parts for line in lines], run

    def stmt(self, d):
        rng = self.rng
        kinds = ["assign"] * 5 + ["bit", "nibble", "concat", "compound"]
        if self.t.mems or self.t.taps:
            kinds += ["word"] * 2
        if d > 0:
            kinds += ["if"] * 3 + ["case", "for", "local"]
            if self.tasks and not self.t.nba:
                kinds += ["task"] * 2
            if self.can_return:
                kinds += ["return"]
        return getattr(self, "s_" + rng.choice(kinds))(d)

    def s_assign(self, d):
        rng, nba = self.rng, self.t.nba
        op = "<=" if nba else "="
        if self.t.reals and (not self.t.vecs or rng.random() < 0.35):
            name, e = rng.choice(self.t.reals), self.x.real(2)
        else:
            name, e = rng.choice(self.t.vecs), self.x.vec(3)

        def run(env):
            value = e.ev(env)
            store(env, nba, name, lambda old: value)

        return [f"{name} {op} {e.sv};"], run

    def s_bit(self, d):
        nba = self.t.nba
        name, i, c = self.rng.choice(self.t.vecs), self.x.index(1), self.x.cond(1)

        def run(env):
            k, value = i.ev(env), int(c.ev(env))
            store(env, nba, name, lambda old: old & ~(1 << k) | value << k)

        return [f"{name}[{i.sv}] {'<=' if nba else '='} {c.sv};"], run

    def s_nibble(self, d):
        nba = self.t.nba
        name, e = self.rng.choice(self.t.vecs), self.x.vec(2)
        if self.rng.random() < 0.5:
            i = self.x.vec(1)
            sel, pos = f"2'({i.sv})+:4", lambda env: i.ev(env) & 3
        else:
            k = self.rng.randrange(5)
            sel, pos = f"{k + 3}:{k}", lambda env: k

        def run(env):
            k, value = pos(env), e.ev(env) & 0xF
            store(env, nba, name, lambda old: old & ~(0xF << k) | value << k)

        return [f"{name}[{sel}] {'<=' if nba else '='} 4'({e.sv});"], run

    def s_concat(self, d):
        nba = self.t.nba
        if len(self.t.vecs) < 2:
            return self.s_assign(d)
        a, b = self.rng.sample(self.t.vecs, 2)
        x, y = self.x.vec(2), self.x.vec(2)

        def run(env):
            hi, lo = x.ev(env), y.ev(env)
            store(env, nba, a, lambda old: hi)
            store(env, nba, b, lambda old: lo)

        return [f"{{{a}, {b}}} {'<=' if nba else '='} {{{x.sv}, {y.sv}}};"], run

    def s_compound(self, d):
        if self.t.nba:
            return self.s_assign(d)
        name, e = self.rng.choice(self.t.vecs), self.x.vec(2)
        op, fn = self.rng.choice([("+=", lambda x, y: x + y), ("^=", lambda x, y: x ^ y),
                                  ("-=", lambda x, y: x - y)])

        def run(env):
            env[name] = fn(env[name], e.ev(env)) & MASK

        return [f"{name} {op} {e.sv};"], run

    def s_word(self, d):
        nba, op = self.t.nba, "<=" if self.t.nba else "="
        use_mem = self.t.mems and (not self.t.taps or self.rng.random() < 0.6)
        name = self.rng.choice(self.t.mems if use_mem else self.t.taps)
        i, e = self.x.index(2), self.x.vec(2) if use_mem else self.x.real(2)

        def run(env):
            k, value = i.ev(env), e.ev(env)
            store(env, nba, name, set_word(k, value))

        return [f"{name}[{i.sv}] {op} {e.sv};"], run

    def s_if(self, d):
        c = self.x.cond(2)
        then, run_then = self.block(self.rng.randint(1, 2), d - 1)
        other, run_other = self.block(self.rng.randint(0, 2), d - 1)
        lines = [f"if ({c.sv}) begin", *indent(then), "end"]
        if other:
            lines[-1:] = ["end else begin", *indent(other), "end"]
        return lines, lambda env: (run_then if c.ev(env) else run_other)(env)

    def s_case(self, d):
        sel = self.x.vec(1)
        arms = {k: self.block(1, d - 1) for k in self.rng.sample(range(4), self.rng.randint(1, 3))}
        default = self.block(1, d - 1)
        lines = [f"case (2'({sel.sv}))"]
        for k, (body, _) in arms.items():
            lines += [f"  2'd{k}: begin", *indent(body, 2), "  end"]
        lines += ["  default: begin", *indent(default[0], 2), "  end", "endcase"]
        return lines, lambda env: arms.get(sel.ev(env) & 3, default)[1](env)

    def s_for(self, d):
        name, n = self.fresh("i"), self.rng.randint(2, 5)
        body, run_body = self.nested(self.x.extended(idx=[name])).block(1, d - 1)

        def run(env):
            for k in range(n):
                env.local[name] = k
                run_body(env)
            env.local.pop(name)

        return [f"for (int {name} = 0; {name} < {n}; {name}++) begin", *indent(body), "end"], run

    def s_local(self, d):
        """A block with its own variable, which is always assigned before it is read."""
        name = self.fresh("l")
        e = self.x.vec(2)
        t = self.t
        targets = t if t.nba else Targets(False, t.vecs + [name], t.reals, t.mems, t.taps)
        body, run_body = self.nested(self.x.extended(vecs=[name]), targets).block(2, d - 1)

        def run(env):
            env.local[name] = e.ev(env)
            try:
                run_body(env)
            finally:
                env.local.pop(name)

        return [f"begin : b_{name}", f"  logic [7:0] {name};", f"  {name} = {e.sv};",
                *indent(body), "end"], run

    def s_task(self, d):
        task, arg = self.rng.choice(self.tasks), self.x.vec(2)
        out = self.rng.choice(self.t.vecs)

        def run(env):
            env[out] = task.call(env, [arg.ev(env), env[out]])

        return [f"{task.name}({arg.sv}, {out});"], run

    def s_return(self, d):
        c, e = self.x.cond(1), self.can_return(2)

        def run(env):
            if c.ev(env):
                raise Return(e.ev(env))

        return [f"if ({c.sv}) return {e.sv};"], run


def indent(lines, n=1):
    return ["  " * n + line for line in lines]


# --- Subroutines -----------------------------------------------------------


class Function:
    """A function of two vectors, or of a real and a vector, or a task (input, inout)."""

    def __init__(self, rng, name, kind, exprs):
        self.name, self.kind = name, kind
        real = kind == "real"
        arg0, arg1, res = f"{name}_a", f"{name}_b", f"{name}_r"
        x = exprs.extended(vecs=[arg1] if real else [arg0, arg1], reals=[arg0] if real else [])
        init = x.real(1) if real else x.vec(1)
        x = x.extended(reals=[res]) if real else x.extended(vecs=[res])
        if kind == "task":
            targets, ret = Targets(False, [arg1, res]), None
        elif real:
            targets, ret = Targets(False, [arg1], [res]), x.real
        else:
            targets, ret = Targets(False, [arg0, res]), x.vec
        body, run_body = StmtGen(rng, x, targets, can_return=ret).block(rng.randint(1, 3), 2)
        typ = "real" if real else "logic [7:0]"
        self.args, self.res = (arg0, arg1), res
        self.init, self.run_body = init, run_body
        if kind == "task":
            self.lines = [f"task automatic {name}(input logic [7:0] {arg0}, "
                          f"inout logic [7:0] {arg1});", f"  logic [7:0] {res};",
                          f"  {res} = {init.sv};", *indent(body), f"  {arg1} = {arg1} ^ {res};",
                          "endtask"]
        else:
            self.lines = [f"function automatic {typ} {name}(input {typ} {arg0}, "
                          f"input logic [7:0] {arg1});", f"  {typ} {res};",
                          f"  {res} = {init.sv};", *indent(body), f"  return {res};",
                          "endfunction"]

    def call(self, env, args):
        # Module variables are visible with their current values; arguments are copies.
        inner = Env(env.module, dict(zip(self.args, args)))
        inner.local[self.res] = None
        inner.local[self.res] = self.init.ev(inner)
        try:
            self.run_body(inner)
        except Return as ret:
            return ret.args[0]
        if self.kind == "task":
            return inner.local[self.args[1]] ^ inner.local[self.res]
        return inner.local[self.res]


# --- Modules ---------------------------------------------------------------


class Leaf:
    """A small child module with a register, a combinational output, and an assertion whose
    verdict differs between instances."""

    def __init__(self, rng, name):
        self.name = name
        self.magic = None
        f = Function(rng, f"{name}_f", "vec", ExprGen(rng, [], []))
        x = ExprGen(rng, ["x", "y", "q"], [], funcs=[f])
        self.f, self.z = f, x.vec(3)
        self.body = StmtGen(rng, x, Targets(True, ["q"])).block(2, 2)
        self.init = rng.randrange(256)

    def text(self):
        return [f"module {self.name} #(parameter logic [7:0] K = 8'd0) (input logic clk, "
                "input logic [7:0] x, input logic [7:0] y, output logic [7:0] z, "
                "output logic [7:0] q);",
                *indent(self.f.lines), f"  initial q = 8'd{self.init};",
                f"  assign z = {self.z.sv} ^ K;", "  always @(posedge clk) begin",
                *indent(self.body[0], 2), "  end", "`ifndef __ICARUS__",
                f"  c_magic: assert property (@(posedge clk) (q ^ z) != 8'd{self.magic});",
                "`endif", "endmodule"]


class Instance:
    def __init__(self, leaf, path, k, x, y, z, q):
        self.leaf, self.path, self.k = leaf, path, k
        self.x, self.y = x, y  # functions of the parent's variables
        self.z, self.q = z, q  # functions that store an output in the parent
        self.vars = {"q": leaf.init, "x": 0, "y": 0}
        self.seen = []

    def comb(self, top):
        env = Env(self.vars)
        self.vars["x"], self.vars["y"] = self.x(top), self.y(top)
        z = self.leaf.z.ev(env) ^ self.k
        self.seen.append(self.vars["q"] ^ z)
        self.z(top, z)
        self.q(top, self.vars["q"])

    def clock(self, updates):
        env = Env(self.vars)
        self.leaf.body[1](env)
        updates.append((self.vars, env.nba))


class Design:
    """A closed design: a cycle counter `n` selects constant stimulus and expected values."""

    def __init__(self, rng, ticks):
        self.rng, self.ticks = rng, ticks
        self.decls, self.items = [], []
        self.comb, self.clocked, self.instances = [], [], []
        self.vars = {}
        self.checked = []  # (name, "vec" or "real")
        self.stim = {n: [rng.randrange(256) for _ in range(ticks)] for n in ("in0", "in1", "in2")}
        self.rstim = {n: [Fraction(rng.randint(-256, 256), 64) for _ in range(ticks)]
                      for n in ("rin0", "rin1")}
        self.rst_n = [0] + [int(rng.random() < 0.85) for _ in range(ticks - 1)]
        self.build()

    def declare(self, name, kind, value):
        words = f"[0:{DEPTH - 1}]" if isinstance(value, tuple) else ""
        self.decls.append(f"{'real' if kind == 'real' else 'logic [7:0]'} {name}{words};")
        self.vars[name] = value
        if not words:
            self.checked.append((name, kind))

    def build(self):
        rng = self.rng
        self.leaf = Leaf(rng, "leaf")
        pure = ExprGen(rng, [], [])
        self.subs = [Function(rng, "f0", "vec", pure)]
        pure = ExprGen(rng, [], [], funcs=self.subs[:1])
        self.subs += [Function(rng, "f1", "vec", pure), Function(rng, "r0", "real", pure),
                      Function(rng, "t0", "task", pure)]
        funcs, rfuncs, tasks = self.subs[:2], self.subs[2:3], self.subs[3:]

        # State first: everything else may read it.
        regs = [f"q{i}" for i in range(3)]      # non-blocking, reset asynchronously
        self.reset = {n: rng.randrange(256) for n in regs}
        self.reset |= {"vq": Fraction(rng.randint(-64, 64), 64),
                       "mem": tuple(rng.randrange(256) for _ in range(DEPTH)),
                       "tap": tuple(Fraction(rng.randint(-64, 64), 32) for _ in range(DEPTH))}
        for name, value in self.reset.items():
            first = value[0] if isinstance(value, tuple) else value
            self.declare(name, "real" if isinstance(first, Fraction) else "vec", value)
        blk = [f"b{i}" for i in range(2)]       # blocking, initialized
        self.init = {n: rng.randrange(256) for n in blk} | {"vb": Fraction(rng.randint(-64, 64), 64)}
        for name, value in self.init.items():
            self.declare(name, "real" if name == "vb" else "vec", value)

        vecs, reals = ["in0", "in1", "in2", *regs, *blk], ["rin0", "rin1", "vq", "vb"]
        mems, taps = ["mem"], ["tap"]

        def exprs():
            return ExprGen(rng, vecs, reals, mems, taps, funcs=funcs, rfuncs=rfuncs)

        # Combinational blocks and instances; each reads only what was declared before it.
        for i in range(2):
            c, r = [f"c{i}_{k}" for k in range(2)], [f"vc{i}"]
            x = exprs()
            defaults = [(n, x.vec(2)) for n in c] + [(n, x.real(2)) for n in r]
            for n in c:
                self.declare(n, "vec", 0)
            self.declare(r[0], "real", Fraction(0))
            x = x.extended(c, r)
            body, run = StmtGen(rng, x, Targets(False, c, r), tasks).block(rng.randint(2, 4), 3)
            # Icarus runs always_comb forever if it changes variables that it also reads, so it
            # evaluates the blocks one after the other when told to.
            self.items += ["`ifdef __ICARUS__", f"always @(step[{i}])", "`else", "always_comb",
                           "`endif", "begin", *indent(f"{n} = {e.sv};" for n, e in defaults),
                           *indent(body), "end"]

            def execute(env, defaults=defaults, run=run):
                for n, e in defaults:
                    env[n] = e.ev(env)
                run(env)

            self.comb.append(execute)
            vecs += c
            reals += r
            (self.add_array if i == 0 else self.add_loop)(exprs(), vecs, mems)

        # A clocked block with asynchronous reset and one that uses blocking assignments, a
        # static local variable, and a function that reads the variables assigned before the call.
        x = exprs()
        body, run_nba = StmtGen(rng, x, Targets(True, regs, ["vq"], mems[:1], ["tap"])).block(
            rng.randint(3, 6), 3)
        resets = []
        for n, v in self.reset.items():
            if isinstance(v, tuple):
                resets += [f"{n}[{k}] <= {self.lit(w)};" for k, w in enumerate(v)]
            else:
                resets.append(f"{n} <= {self.lit(v)};")
        self.items += ["always_ff @(posedge clk or negedge rst_n)", "  if (!rst_n) begin",
                       *indent(resets, 2), "  end else begin", *indent(body, 2), "  end"]
        self.clocked.append(run_nba)

        peek = Function(rng, "peek", "vec", ExprGen(rng, blk, ["vb"]))
        self.subs.append(peek)
        x = ExprGen(rng, vecs + ["sl"], reals, mems, taps, funcs=[*funcs, peek], rfuncs=rfuncs)
        body, run_blk = StmtGen(rng, x, Targets(False, blk + ["sl"], ["vb"]), tasks).block(
            rng.randint(3, 6), 3)
        self.static = rng.randrange(256)
        self.vars["sl"] = self.static
        self.items += [f"initial begin", *indent(f"{n} = {self.lit(v)};"
                                                 for n, v in self.init.items()), "end",
                       "always @(posedge clk) begin : blk",
                       f"  static logic [7:0] sl = 8'd{self.static};", *indent(body), "end"]
        self.clocked.append(run_blk)

    def add_array(self, x, vecs, mems):
        """`leaf u[N:0] (...)` with packed vectors that are split between the instances."""
        n = self.rng.randint(2, 4)
        lo = self.rng.randint(0, 2)
        xs, ys = [x.vec(2) for _ in range(n)], x.vec(2)
        self.decls += [f"wire [{8 * n - 1}:0] ua_z, ua_q;"]
        k = self.rng.randrange(256)
        self.items += [f"leaf #(.K(8'd{k})) ua[{lo + n - 1}:{lo}] (.clk(clk), "
                       f".x({{{', '.join(e.sv for e in reversed(xs))}}}), .y({ys.sv}), "
                       ".z(ua_z), .q(ua_q));"]
        for i in range(n):
            for port in "zq":
                self.declare(f"ua{i}_{port}", "vec", 0)
                self.items.append(f"assign ua{i}_{port} = ua_{port}[{8 * i}+:8];")
                vecs.append(f"ua{i}_{port}")
            self.instances.append(Instance(
                self.leaf, f"ua[{lo + i}]", k, xs[i].ev, ys.ev,
                lambda env, v, i=i: env.__setitem__(f"ua{i}_z", v),
                lambda env, v, i=i: env.__setitem__(f"ua{i}_q", v)))
            self.comb.append(self.instances[-1].comb)

    def add_loop(self, x, vecs, mems):
        """A generate loop that connects its instances to the words of a memory."""
        n, first = self.rng.randint(2, 4), self.rng.randint(0, 3)
        y = x.vec(2)
        self.decls.append(f"wire [7:0] gz[0:{DEPTH - 1}];")
        self.items += [f"for (genvar g = {first}; g < {first + n}; g++) begin : gl",
                       "  wire [7:0] gq;",
                       f"  leaf #(.K(8'(g * 37))) u (.clk, .x(mem[g]), .y({y.sv}), .z(gz[g]), "
                       ".q(gq));", "end"]
        for i in range(first, first + n):
            self.declare(f"g{i}_z", "vec", 0)
            self.declare(f"g{i}_q", "vec", 0)
            self.items += [f"assign g{i}_z = gz[{i}];", f"assign g{i}_q = gl[{i}].gq;"]
            vecs += [f"g{i}_z", f"g{i}_q"]
            self.instances.append(Instance(
                self.leaf, f"gl[{i}].u", i * 37 & MASK, lambda env, i=i: env["mem"][i], y.ev,
                lambda env, v, i=i: env.__setitem__(f"g{i}_z", v),
                lambda env, v, i=i: env.__setitem__(f"g{i}_q", v)))
            self.comb.append(self.instances[-1].comb)

    @staticmethod
    def lit(value):
        return real_literal(value) if isinstance(value, Fraction) else f"8'd{value}"

    def simulate(self):
        """Runs the interpreter and returns the values of all checked variables per cycle."""
        rows = []
        for t in range(self.ticks):
            for name, values in (self.stim | self.rstim).items():
                self.vars[name] = values[t]
            if not self.rst_n[t]:
                self.vars |= self.reset  # takes effect at once
            env = Env(self.vars)
            for block in self.comb:
                block(env)
            rows.append({name: self.vars[name] for name, _ in self.checked})
            # Clock edge: both blocks see the old state; `<=` takes effect afterwards.
            updates = []
            for inst in self.instances:
                inst.clock(updates)
            before = Env(dict(self.vars))
            if self.rst_n[t]:
                self.clocked[0](before)
            after = Env(self.vars)
            self.clocked[1](after)
            updates.append((self.vars, before.nba))
            for variables, nba in updates:
                for name, fn in nba:
                    variables[name] = fn(variables[name])
        return rows

    def build_checks(self):
        """Returns (text, {property: failing cycle or None})."""
        rng, rows = self.rng, self.simulate()
        verdicts = {}
        # The assertion in `leaf` fails first in some instance, and at other times or never in
        # the others.
        self.leaf.magic = rng.choice(rng.choice(self.instances).seen)
        for inst in self.instances:
            verdicts[f"{inst.path}.c_magic"] = \
                inst.seen.index(self.leaf.magic) if self.leaf.magic in inst.seen else None

        case, checks, ok = [], [], []
        exp_decls = [f"{'real' if kind == 'real' else 'logic [7:0]'} exp_{name};"
                     for name, kind in self.checked]
        for t, row in enumerate(rows):
            stim = {**self.stim, **self.rstim}
            assigns = [f"{n} = {self.lit(v[t])};" for n, v in stim.items()]
            assigns += [f"rst_n = 1'b{self.rst_n[t]};"]
            assigns += [f"exp_{n} = {self.lit(v)};" for n, v in row.items()]
            case += [f"  8'd{t}: begin", *indent(assigns, 2), "  end"]
        first = [f"{n} = {self.lit(v[0])};" for n, v in {**self.stim, **self.rstim}.items()]
        first += ["rst_n = 1'b1;"] + [f"exp_{n} = {self.lit(v)};" for n, v in rows[0].items()]
        # One assertion for all values is much faster to check than one for each. With
        # PER_VALUE defined there is also one each, to see what is wrong.
        each = []
        for name, _ in self.checked:
            each.append(f"ok_{name}: assert property (@(posedge clk) live |-> "
                        f"{name} == exp_{name});")
            ok.append(f"({name} == exp_{name})")
        checks += ["`ifdef PER_VALUE", *indent(each), "`endif",
                   "ok_all: assert property (@(posedge clk) live |-> all_ok);"]
        verdicts["ok_all"] = None
        # The same comparison with one wrong expected value must fail in exactly that cycle.
        for name, kind in rng.sample(self.checked, 4):
            t = rng.randrange(self.ticks)
            delta = "0.015625" if kind == "real" else f"8'd{rng.randint(1, 255)}"
            checks.append(f"bad_{name}: assert property (@(posedge clk) live |-> {name} == "
                          f"exp_{name} + (n == 8'd{t} ? {delta} : {'0.0' if kind == 'real' else "8'd0"}));")
            verdicts[f"bad_{name}"] = t

        lines = ["// Generated by tests/stress/fuzz.py", *COUNTING, *self.leaf.text(), "",
                 "module dut (input logic clk, output logic all_ok, output logic live);",
                 "  logic [7:0] n;", "  initial n = 8'd0;",
                 "  always @(posedge clk) n <= n + 8'd1;",
                 f"  assign live = n < 8'd{self.ticks};", "  logic rst_n;",
                 *indent(f"logic [7:0] {n};" for n in self.stim),
                 *indent(f"real {n};" for n in self.rstim),
                 "`ifdef __ICARUS__", "  reg [1:0] step = 0;",
                 "  initial begin #1 step[0] = 1; #1 step[1] = 1; end",
                 "  always @(posedge clk) begin #1 step[0] = ~step[0]; #1 step[1] = ~step[1]; end",
                 "`endif", *indent(self.decls), *indent(exp_decls),
                 *indent(line for s in self.subs for line in s.lines),
                 "  always_comb begin", "    case (n)", *indent(case, 2),
                 "      default: begin", *indent(first, 4), "      end", "    endcase", "  end",
                 *indent(self.items), f"  assign all_ok = {' && '.join(ok)};",
                 "`ifndef __ICARUS__", *indent(checks), "`endif", "endmodule", ""]
        return "\n".join(lines), verdicts
