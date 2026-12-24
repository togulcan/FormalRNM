// SPDX-License-Identifier: MIT
//
// Proof engines against exhaustive explicit-state search. Random transition systems with at most
// 2^14 (state, input) pairs are explored completely by a small evaluator that shares nothing
// with the Z3 encoding, so every verdict, failure cycle, vacuity flag, and assumption conflict
// has a known right answer.

#include "bmc.hpp"
#include "coi.hpp"
#include "ir.hpp"
#include "ir_simplify.hpp"
#include "smt_exporter.hpp"
#include "vacuity.hpp"

#include <catch2/catch_test_macros.hpp>
#include <z3++.h>

#include <algorithm>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::ir;

namespace {

using Values = std::vector<uint64_t>; ///< Indexed by signal id.

uint64_t mask(uint32_t w) { return (uint64_t{1} << w) - 1; }

int64_t asSigned(uint64_t v, uint32_t w) {
    return (v >> (w - 1)) & 1 ? static_cast<int64_t>(v) - (int64_t{1} << w)
                              : static_cast<int64_t>(v);
}

uint64_t eval(const TransitionSystem& ts, const ExprPtr& e, const Values& vals) {
    const uint32_t w = e->sort.width;
    if (e->op == Op::ConstBV) {
        uint64_t v = 0;
        for (size_t i = 0; i < e->bits().size(); ++i)
            v |= uint64_t{e->bits()[i]} << i;
        return v;
    }
    if (e->op == Op::Var) {
        const Signal& s = ts.signals[e->var()];
        return s.kind == SignalKind::Wire ? eval(ts, s.def, vals) : vals[e->var()];
    }
    auto arg = [&](size_t i) { return eval(ts, e->args[i], vals); };
    const uint32_t aw = e->args[0]->sort.width;
    const uint64_t a = arg(0);
    if (e->op == Op::Ite)
        return a ? arg(1) : arg(2);
    if (e->op == Op::Concat) {
        uint64_t v = 0;
        for (size_t i = 0; i < e->args.size(); ++i)
            v = (v << e->args[i]->sort.width) | arg(i);
        return v;
    }
    const uint64_t b = e->args.size() > 1 ? arg(1) : 0;
    const bool sgn = e->args[0]->sort.isSigned;
    auto less = [&](uint64_t x, uint64_t y) {
        return sgn ? asSigned(x, aw) < asSigned(y, aw) : x < y;
    };
    switch (e->op) {
        case Op::BitNot: return ~a & mask(w);
        case Op::Neg: return (0 - a) & mask(w);
        case Op::LogNot: return !a;
        case Op::RedAnd: return a == mask(aw);
        case Op::RedOr: return a != 0;
        case Op::RedXor: return static_cast<uint64_t>(__builtin_parityll(a));
        case Op::Add: return (a + b) & mask(w);
        case Op::Sub: return (a - b) & mask(w);
        case Op::Mul: return (a * b) & mask(w);
        case Op::BitAnd: return a & b;
        case Op::BitOr: return a | b;
        case Op::BitXor: return a ^ b;
        case Op::Shl: return b >= w ? 0 : (a << b) & mask(w);
        case Op::LShr: return b >= w ? 0 : a >> b;
        case Op::Eq: return a == b;
        case Op::Ne: return a != b;
        case Op::Lt: return less(a, b);
        case Op::Le: return !less(b, a);
        case Op::Gt: return less(b, a);
        case Op::Ge: return !less(a, b);
        case Op::LogAnd: return a && b;
        case Op::LogOr: return a || b;
        case Op::Extract: return (a >> e->lo()) & mask(w);
        case Op::ZExt: return a & mask(w);
        case Op::SExt: return static_cast<uint64_t>(asSigned(a, aw)) & mask(w);
        default: FAIL("operator not supported by the test evaluator"); return 0;
    }
}

/// Generates systems whose expressions cover every bit-vector operator the evaluator knows.
class SystemGen {
public:
    explicit SystemGen(uint64_t seed) : rng_(seed) {}

    TransitionSystem generate() {
        TransitionSystem ts;
        ts.top = "random_system";
        const int states = 2 + pick(2);
        for (int i = 0; i < 2; ++i)
            add(ts, "in" + std::to_string(i), SignalKind::Input, 1 + pick(2));
        std::vector<SignalId> stateIds;
        for (int i = 0; i < states; ++i)
            stateIds.push_back(add(ts, "s" + std::to_string(i), SignalKind::State, 1 + pick(2)));
        for (int i = 0; i < 2; ++i) {
            // The definition may only read signals that exist already, so there are no loops.
            auto sort = randomSort();
            auto def = expr(ts, sort, 2);
            auto id = ts.addSignal({.name = "w" + std::to_string(i),
                                    .sort = sort,
                                    .kind = SignalKind::Wire});
            ts.signals[id].def = def;
        }
        for (SignalId id : stateIds) {
            const Sort sort = ts.signals[id].sort;
            // Without `init` the state starts anywhere; without `next` it holds its value.
            if (pick(5) != 0)
                ts.signals[id].init = mkBV(rng_() & mask(sort.width), sort.width, sort.isSigned);
            if (pick(8) != 0)
                ts.signals[id].next = expr(ts, sort, 3);
        }
        // A counter that may stall, so that some behaviour appears only after many cycles.
        const auto cnt = add(ts, "cnt", SignalKind::State, 4);
        ts.signals[cnt].init = mkBV(rng_() & 15, 4);
        ts.signals[cnt].next =
            mkIte(boolean(ts, 1), mkExpr(Op::Add, Sort::bv(4), {ts.ref(cnt), mkBV(1, 4)}),
                  ts.ref(cnt));
        auto prop = [&](Property::Kind kind, const std::string& name, ExprPtr cond) {
            Property p{.kind = kind, .name = name, .cond = std::move(cond), .enable = mkTrue()};
            if (pick(3) == 0)
                p.enable = boolean(ts, 1);
            return p;
        };
        for (int i = 0; i < pick(3); ++i) {
            ts.properties.push_back(prop(Property::Kind::Assume, "m" + std::to_string(i),
                                         mkOr(boolean(ts, 1), boolean(ts, 1))));
        }
        for (int i = 0; i < 4; ++i) {
            ExprPtr ant = boolean(ts, 1);
            if (pick(2))
                ant = mkAnd(ant, mkExpr(Op::Eq, Sort::boolean(),
                                        {ts.ref(cnt), mkBV(rng_() & 15, 4)}));
            Property p = prop(Property::Kind::Assert, "a" + std::to_string(i),
                              mkImplies(ant, boolean(ts, 2)));
            p.antecedent = ant;
            ts.properties.push_back(std::move(p));
        }
        for (int i = 0; i < 2; ++i) {
            ts.properties.push_back(
                prop(Property::Kind::Cover, "c" + std::to_string(i),
                     mkAnd(boolean(ts, 2), mkAnd(boolean(ts, 1), boolean(ts, 1)))));
        }
        return ts;
    }

private:
    int pick(int n) { return static_cast<int>(rng_() % static_cast<unsigned>(n)); }
    Sort randomSort() { return Sort::bv(1 + pick(3), pick(2) == 1); }

    static SignalId add(TransitionSystem& ts, std::string name, SignalKind kind, int width) {
        return ts.addSignal({.name = std::move(name), .sort = Sort::bv(width), .kind = kind});
    }

    ExprPtr boolean(const TransitionSystem& ts, int depth) {
        static constexpr Op kCompare[] = {Op::Eq, Op::Ne, Op::Lt, Op::Le, Op::Gt, Op::Ge};
        switch (depth == 0 ? 0 : pick(6)) {
            case 1: return mkNot(boolean(ts, depth - 1));
            case 2: {
                static constexpr Op kReduce[] = {Op::RedAnd, Op::RedOr, Op::RedXor};
                return mkExpr(kReduce[pick(3)], Sort::boolean(),
                              {expr(ts, randomSort(), depth - 1)});
            }
            case 3: return mkOr(boolean(ts, depth - 1), boolean(ts, depth - 1));
            case 4: return mkAnd(boolean(ts, depth - 1), boolean(ts, depth - 1));
            default: {
                const Sort s = randomSort();
                const int sub = std::max(depth - 1, 0);
                return mkExpr(kCompare[pick(6)], Sort::boolean(),
                              {expr(ts, s, sub), expr(ts, s, sub)});
            }
        }
    }

    ExprPtr leaf(const TransitionSystem& ts, const Sort& sort) {
        if (pick(4) == 0)
            return mkBV(rng_() & mask(sort.width), sort.width, sort.isSigned);
        const auto id = static_cast<SignalId>(pick(static_cast<int>(ts.signals.size())));
        const Sort& have = ts.signals[id].sort;
        if (have == sort)
            return ts.ref(id);
        return mkExpr(have.isSigned ? Op::SExt : Op::ZExt, sort, {ts.ref(id)});
    }

    ExprPtr expr(const TransitionSystem& ts, const Sort& sort, int depth) {
        if (depth == 0)
            return leaf(ts, sort);
        switch (pick(7)) {
            case 0: return leaf(ts, sort);
            case 1:
                return mkIte(boolean(ts, depth - 1), expr(ts, sort, depth - 1),
                             expr(ts, sort, depth - 1));
            case 2:
                return mkExpr(pick(2) ? Op::BitNot : Op::Neg, sort, {expr(ts, sort, depth - 1)});
            case 3: {
                const uint32_t wide = sort.width + 1 + pick(2);
                const uint32_t lo = pick(static_cast<int>(wide - sort.width) + 1);
                return mkExtract(expr(ts, Sort::bv(wide), depth - 1), lo + sort.width - 1, lo);
            }
            default: {
                static constexpr Op kBinary[] = {Op::Add,    Op::Sub,    Op::Mul, Op::BitAnd,
                                                 Op::BitOr,  Op::BitXor, Op::Shl, Op::LShr,
                                                 Op::Concat, Op::Add};
                const Op op = kBinary[pick(10)];
                if (op == Op::Concat && sort.width >= 2 && !sort.isSigned) {
                    return mkExpr(op, sort,
                                  {expr(ts, Sort::bv(1), depth - 1),
                                   expr(ts, Sort::bv(sort.width - 1), depth - 1)});
                }
                return mkExpr(op == Op::Concat ? Op::Add : op, sort,
                              {expr(ts, sort, depth - 1), expr(ts, sort, depth - 1)});
            }
        }
    }

    std::mt19937_64 rng_;
};

/// Exact answers from a breadth-first search over sets of states.
struct Exploration {
    std::optional<uint32_t> assumeConflict;
    std::vector<std::optional<uint32_t>> firstHit;     ///< Violation or cover hit per property.
    std::vector<std::optional<uint32_t>> firstTrigger; ///< Enable and antecedent hold.
};

Exploration explore(const TransitionSystem& ts, uint32_t depth) {
    std::vector<SignalId> states, inputs;
    for (SignalId id = 0; id < ts.signals.size(); ++id) {
        if (ts.signals[id].kind == SignalKind::State)
            states.push_back(id);
        else if (ts.signals[id].kind == SignalKind::Input)
            inputs.push_back(id);
    }
    // Calls `fn` for every assignment to `ids` on top of `vals`.
    auto forAll = [&](const std::vector<SignalId>& ids, Values vals, auto&& fn) {
        uint32_t bits = 0;
        for (SignalId id : ids)
            bits += ts.signals[id].sort.width;
        for (uint64_t code = 0; code < (uint64_t{1} << bits); ++code) {
            uint64_t rest = code;
            for (SignalId id : ids) {
                vals[id] = rest & mask(ts.signals[id].sort.width);
                rest >>= ts.signals[id].sort.width;
            }
            fn(vals);
        }
    };
    auto on = [&](const ExprPtr& e, const Values& v) { return !e || eval(ts, e, v) != 0; };

    std::set<Values> layer;
    forAll(states, Values(ts.signals.size(), 0), [&](const Values& v) {
        for (SignalId id : states) {
            if (ts.signals[id].init && eval(ts, ts.signals[id].init, v) != v[id])
                return;
        }
        layer.insert(v);
    });

    // What happens in one cycle that starts in a given state, over all legal inputs.
    struct Step {
        std::set<Values> next;
        std::vector<bool> hit, trigger;
        bool legal = false;
    };
    std::map<Values, Step> steps;
    auto stepFrom = [&](const Values& s) -> const Step& {
        auto [it, isNew] = steps.try_emplace(s);
        Step& step = it->second;
        if (!isNew)
            return step;
        step.hit.resize(ts.properties.size());
        step.trigger.resize(ts.properties.size());
        forAll(inputs, s, [&](const Values& v) {
            for (const auto& p : ts.properties) {
                if (p.kind == Property::Kind::Assume && on(p.enable, v) && !on(p.cond, v))
                    return;
            }
            step.legal = true;
            for (size_t i = 0; i < ts.properties.size(); ++i) {
                const auto& p = ts.properties[i];
                if (p.kind == Property::Kind::Assume || !on(p.enable, v))
                    continue;
                const bool triggered = on(p.antecedent, v);
                const bool cond = on(p.cond, v);
                step.trigger[i] = step.trigger[i] || triggered;
                if (p.kind == Property::Kind::Cover ? triggered && cond : !cond)
                    step.hit[i] = true;
            }
            Values n(ts.signals.size(), 0);
            for (SignalId id : states) {
                const auto& sig = ts.signals[id];
                n[id] = sig.next ? eval(ts, sig.next, v) : v[id];
            }
            step.next.insert(std::move(n));
        });
        return step;
    };

    Exploration out;
    out.firstHit.resize(ts.properties.size());
    out.firstTrigger.resize(ts.properties.size());
    // First hits need no new states to be explored once a layer adds none. An assumption conflict
    // concerns whole layers, so all layers up to `depth` are visited.
    std::set<Values> reached;
    for (uint32_t t = 0;; ++t) {
        const size_t before = reached.size();
        reached.insert(layer.begin(), layer.end());
        if (reached.size() == before && t >= depth)
            break;
        std::set<Values> next;
        bool legal = false;
        for (const Values& s : layer) {
            const Step& step = stepFrom(s);
            legal = legal || step.legal;
            next.insert(step.next.begin(), step.next.end());
            for (size_t i = 0; i < ts.properties.size(); ++i) {
                if (step.hit[i] && !out.firstHit[i])
                    out.firstHit[i] = t;
                if (step.trigger[i] && !out.firstTrigger[i])
                    out.firstTrigger[i] = t;
            }
        }
        if (!legal) {
            out.assumeConflict = t;
            break;
        }
        layer = std::move(next);
    }
    return out;
}

/// Runs an exported script with Z3's own SMT-LIB2 front end.
std::string evalScript(const std::string& script) {
    z3::context ctx;
    std::string out = Z3_eval_smtlib2_string(ctx, ("(set-option :timeout 20000)\n" + script).c_str());
    std::erase_if(out, [](char c) { return c == '\n' || c == '\r' || c == ' '; });
    return out;
}

struct Totals {
    int failed = 0, deepFailed = 0, proven = 0, open = 0, vacuous = 0, conflicts = 0;
};

constexpr uint32_t kDepth = 4;

/// Checks every verdict of `engine` for one system.
void compare(const TransitionSystem& ts, const Exploration& truth, Engine engine, bool coi,
             Totals& totals) {
    INFO("engine " << toString(engine) << " coi " << coi);
    const auto conflict = truth.assumeConflict && *truth.assumeConflict < kDepth
                              ? truth.assumeConflict
                              : std::nullopt;
    totals.conflicts += conflict.has_value();
    const bool spacer = engine == Engine::Spacer;
    const CheckReport rep = check(ts, {.depth = kDepth,
                                       .engine = engine,
                                       .enableCoi = coi,
                                       // A resource limit is reproducible, unlike a time limit.
                                       .rlimit = spacer ? 5'000'000u : 0u,
                                       // The parallel scheduler must give the same answers.
                                       .jobs = coi ? 1u : 3u});
    CHECK(rep.assumptionsConsistent == !conflict.has_value());
    CHECK(rep.assumeConflictCycle == conflict);

    size_t r = 0;
    for (size_t i = 0; i < ts.properties.size(); ++i) {
        const auto& p = ts.properties[i];
        if (p.kind == Property::Kind::Assume)
            continue;
        const PropertyResult& res = rep.results.at(r++);
        INFO("property " << p.name << ": " << toString(res.status) << " " << res.detail);
        REQUIRE(res.name == p.name);
        const auto hit = truth.firstHit[i];
        const auto hitStatus = res.isCover() ? CheckStatus::Covered : CheckStatus::Fail;

        if (hit && *hit < kDepth) {
            CHECK(res.status == hitStatus);
        } else if (!(hit && spacer)) {
            // Only Spacer may look beyond the bound.
            CHECK(res.status != CheckStatus::Fail);
            CHECK(res.status != CheckStatus::Covered);
            CHECK(res.status != CheckStatus::Unknown);
        }
        if (res.status == hitStatus) {
            // Traces must be as short as possible.
            REQUIRE(res.cex.has_value());
            CHECK(res.cex->failCycle == hit);
            ++totals.failed;
            totals.deepFailed += hit && *hit >= kDepth;
        } else if (res.status == CheckStatus::Proven ||
                   res.detail.find("at any depth") != std::string::npos) {
            // Unbounded verdicts must be true for all cycles.
            CHECK_FALSE(hit.has_value());
            ++totals.proven;
        } else {
            ++totals.open;
        }
        if (!res.isCover() && res.status != CheckStatus::Fail) {
            const auto trig = truth.firstTrigger[i];
            CHECK(res.vacuous == !(trig && *trig < kDepth));
            totals.vacuous += res.vacuous;
        }
    }
}

} // namespace

TEST_CASE("BMC, k-Induction, and exports agree with exhaustive search", "[engines][bounded]") {
    Totals bmc, ind;
    int scripts = 0;
    for (uint64_t seed = 1; seed <= 50; ++seed) {
        const TransitionSystem ts = SystemGen(seed).generate();
        const Exploration truth = explore(ts, kDepth);
        TransitionSystem simplified = ts;
        simplify(simplified);
        INFO("seed " << seed << "\n" << IrPrinter(ts).dump());

        // Simplification must not change any answer.
        const Exploration again = explore(simplified, kDepth);
        REQUIRE(again.firstHit == truth.firstHit);
        REQUIRE(again.firstTrigger == truth.firstTrigger);
        CHECK(again.assumeConflict == truth.assumeConflict);

        for (bool coi : {true, false}) {
            compare(coi ? ts : simplified, truth, Engine::Bmc, coi, bmc);
            compare(coi ? simplified : ts, truth, Engine::KInduction, coi, ind);
        }

        for (size_t i = 0; i < ts.properties.size(); ++i) {
            if (ts.properties[i].kind == Property::Kind::Assume)
                continue;
            INFO("export of " << ts.properties[i].name);
            const auto hit = truth.firstHit[i];
            const std::string smt = exportSmt(ts, {.format = SmtFormat::Smt2,
                                                   .depth = kDepth,
                                                   .property = ts.properties[i].name,
                                                   .enableCoi = seed % 2 == 0});
            CHECK(evalScript(smt) == (hit && *hit < kDepth ? "sat" : "unsat"));
            ++scripts;
        }

        const VacuityReport vac = VacuityChecker(ts).check({.depth = kDepth});
        CHECK(vac.assumptionsConsistent ==
              !(truth.assumeConflict && *truth.assumeConflict < kDepth));
        for (const auto& pv : vac.properties) {
            const auto it = std::find_if(ts.properties.begin(), ts.properties.end(),
                                         [&](const Property& p) { return p.name == pv.name; });
            const auto trig = truth.firstTrigger[static_cast<size_t>(it - ts.properties.begin())];
            INFO("vacuity of " << pv.name);
            CHECK(pv.triggered == (trig && *trig < kDepth));
            if (pv.triggered)
                CHECK(pv.firstTriggerCycle == trig);
        }
    }
    std::cout << "[ENGINE ORACLE] bmc_failed=" << bmc.failed << " kinduction_failed=" << ind.failed
              << " proven=" << ind.proven << " vacuous=" << bmc.vacuous
              << " conflicts=" << bmc.conflicts << " scripts=" << scripts << '\n';
    // Guards against a generator that produces only trivial systems.
    CHECK(bmc.failed >= 100);
    CHECK(ind.proven >= 40);
    CHECK(bmc.vacuous >= 20);
    CHECK(bmc.conflicts >= 2);
}

TEST_CASE("Spacer agrees with exhaustive search", "[engines][spacer]") {
    Totals totals;
    for (uint64_t seed = 1001; seed <= 1032; ++seed) {
        const TransitionSystem ts = SystemGen(seed).generate();
        const Exploration truth = explore(ts, kDepth);
        INFO("seed " << seed << "\n" << IrPrinter(ts).dump());
        compare(ts, truth, Engine::Spacer, seed % 2 == 0, totals);
    }
    std::cout << "[SPACER ORACLE] failed=" << totals.failed << " beyond_depth=" << totals.deepFailed
              << " proven=" << totals.proven << " open=" << totals.open << '\n';
    CHECK(totals.deepFailed >= 3);
    CHECK(totals.proven >= 15);
}
