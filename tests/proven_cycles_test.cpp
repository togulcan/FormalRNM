// SPDX-License-Identifier: MIT
//
// Bounded search adds the fact that a property holds in a cycle before it checks the next one.
// These tests check that the fact changes no verdict, no failure cycle and no trace, wherever a
// failure is, and that it keeps designs with products of signals within reach.

#include "audit/exact_arith.hpp"
#include "audit/trace_validator.hpp"
#include "bmc.hpp"
#include "frontend_test_helpers.hpp"
#include "ir_simplify.hpp"
#include "model_checker.hpp"
#include "vacuity.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::audit;
using namespace formalrnm::test;

// Read by LeakSanitizer, unused in other builds. Suppresses a leak in Z3 5.5.0: when a limit
// expires in `try_bivar_hensel_lift` (src/math/polynomial/polynomial.cpp), the exception skips the
// `dealloc` of its coefficient vectors. It matches only with the ASAN_OPTIONS that
// tests/CMakeLists.txt sets.
extern "C" const char* __lsan_default_suppressions();
extern "C" const char* __lsan_default_suppressions() {
    return "leak:try_bivar_hensel_lift\n";
}

namespace {

const Property& propertyNamed(const TransitionSystem& ts, const std::string& name) {
    const Property* p = findProperty(ts, name);
    REQUIRE(p != nullptr);
    return *p;
}

/// Replays a failure or a cover hit with exact arithmetic that does not use Z3.
void validateTrace(const TransitionSystem& ts, const PropertyResult& res) {
    REQUIRE(res.cex.has_value());
    CHECK(res.cex->warning.empty());
    CHECK(res.cex->cycles.size() == res.cex->failCycle + 1);
    CHECK(TraceValidator(ts).validate(*res.cex, propertyNamed(ts, res.name),
                                      res.isCover() ? TraceValidator::TraceKind::CoverHit
                                                    : TraceValidator::TraceKind::AssertFail) == "");
}

// ---- A failure in every cycle ------------------------------------------------------------------

constexpr uint32_t kDepth = 4;
constexpr uint32_t kLastCycle = kDepth + 1; ///< The last two failures are beyond the depth.

/// A design in which `reached(k)` first holds in cycle k, for any input.
struct Family {
    const char* name;
    const char* body;
    std::string (*reached)(uint32_t k);
};

std::string num(uint32_t k) { return std::to_string(k); }
std::string real(uint32_t k) { return std::to_string(k) + ".0"; }

const Family kFamilies[] = {
    {"counter", "", [](uint32_t k) { return "n == " + num(k); }},
    {"linear", "real v = 0.0; always_ff @(posedge clk) v <= v + 1.0;",
     [](uint32_t k) { return "v >= " + real(k); }},
    {"slew", "real v = 0.0; always_ff @(posedge clk) v <= v + g; "
             "always_comb assume (g >= 0.0 && g <= 1.0);",
     [](uint32_t k) { return "v >= " + real(k); }},
    {"product", "real v = 1.0; always_ff @(posedge clk) v <= v * g; "
                "always_comb assume (g >= 1.5 && g <= 2.0);",
     [](uint32_t k) { return "v >= " + real(1u << k); }},
    {"itor", "real v; always_comb v = $itor(n) * g; "
             "always_comb assume (g >= 1.5 && g <= 2.0);",
     [](uint32_t k) { return "v >= " + real(2 * k); }},
    {"rtoi", "real v = 0.0; int i; always_ff @(posedge clk) v <= v + g; "
             "always_comb i = $rtoi(v); always_comb assume (g >= 0.5 && g <= 1.0);",
     [](uint32_t k) { return "i == " + num(k); }},
    {"divide", "real v = 1.0; always_ff @(posedge clk) v <= v / g; "
               "always_comb assume (g >= 0.5 && g <= 0.75);",
     [](uint32_t k) { return "v >= " + real(1u << k); }},
};

/// One assertion that fails and one cover that is hit in each cycle up to `kLastCycle`, in the
/// given form, and some of each that never fail or are never hit.
std::string source(const Family& f, const std::string& form) {
    std::string s = "module m(input logic clk, input logic en, input real g);\n"
                    "  logic [3:0] n = 0;\n"
                    "  always_ff @(posedge clk) if (n < 9) n <= n + 1;\n  " +
                    std::string(f.body) + "\n  default clocking @(posedge clk); endclocking\n";
    for (uint32_t k = 0; k <= kLastCycle; ++k) {
        const std::string hit = "(" + f.reached(k) + ")";
        std::string prop, seq;
        if (form == "plain") {
            prop = "!" + hit;
            seq = hit;
        } else if (form == "implication") {
            prop = hit + " |-> 1'b0";
            seq = hit + " && en";
        } else if (form == "disable") {
            prop = "disable iff (!en) !" + hit;
            seq = "disable iff (!en) " + hit;
        } else { // The failure shows one cycle after the antecedent.
            prop = "!" + hit + " |=> !" + hit;
            seq = "1'b1 ##0 " + hit;
        }
        s += "  a" + num(k) + ": assert property (" + prop + ");\n";
        s += "  c" + num(k) + ": cover property (" + seq + ");\n";
    }
    return s + "  a_never: assert property (n <= 9);\n  c_never: cover property (n > 9);\n"
               "endmodule\n";
}

/// Returns the number of properties for which the inductive step reached the resource limit.
int checkFamily(const Family& f, const std::string& form, const CheckOptions& opts, bool simple) {
    INFO(f.name << " " << form << " " << toString(opts.engine) << " coi=" << opts.enableCoi
                << " jobs=" << opts.jobs << " simplified=" << simple);
    TransitionSystem ts = convertInline(source(f, form));
    if (simple)
        simplify(ts);
    const CheckReport rep = check(ts, opts);
    CHECK(rep.assumptionsConsistent);
    REQUIRE(rep.results.size() == 2 * (kLastCycle + 1) + 2);
    int openSteps = 0;
    for (const auto& res : rep.results) {
        INFO(res.name << ": " << toString(res.status) << " " << res.detail);
        const auto hit = res.isCover() ? CheckStatus::Covered : CheckStatus::Fail;
        if (res.name.ends_with("never")) {
            CHECK(res.status != hit);
            CHECK(res.status != CheckStatus::Unknown);
            continue;
        }
        uint32_t cycle = static_cast<uint32_t>(res.name[1] - '0');
        // In cycle 0 no earlier cycle can start an attempt. The value then stays reached.
        if (form == "delayed" && !res.isCover() && cycle == 0) {
            CHECK(res.status != hit);
            continue;
        }
        // k-induction stops where the solver gives up on its step, before the later cycles.
        if (res.status == CheckStatus::Unknown && opts.rlimit != 0) {
            CHECK(res.detail.find("inductive step") != std::string::npos);
            ++openSteps;
            continue;
        }
        if (cycle < opts.depth) {
            REQUIRE(res.status == hit);
        } else {
            CHECK(res.status != hit);
            CHECK(res.status != CheckStatus::Unknown);
            CHECK(res.status != CheckStatus::Proven);
            continue;
        }
        REQUIRE(res.cex.has_value());
        CHECK(res.cex->failCycle == cycle);
        validateTrace(ts, res);
    }
    return openSteps;
}

} // namespace

TEST_CASE("Failures in every cycle are found where they are", "[proven_cycles][positions]") {
    for (const Family& f : kFamilies) {
        for (const std::string form : {"plain", "implication", "disable", "delayed"}) {
            checkFamily(f, form, {.depth = kDepth}, true);
            checkFamily(f, form, {.depth = kDepth, .enableCoi = false}, false);
        }
        checkFamily(f, "plain", {.depth = kDepth, .jobs = 4}, false);
        checkFamily(f, "plain", {.depth = kDepth, .checkVacuity = false}, true);
    }
}

TEST_CASE("The base case of k-induction finds failures in every cycle",
          "[proven_cycles][kinduction]") {
    int openSteps = 0, total = 0;
    for (const Family& f : kFamilies) {
        for (const std::string form : {"plain", "implication", "disable", "delayed"}) {
            for (const bool coi : {true, false}) {
                openSteps += checkFamily(f, form,
                                         {.depth = kDepth, .engine = Engine::KInduction,
                                          .enableCoi = coi, .rlimit = 500'000},
                                         coi);
                total += 2 * (kLastCycle + 1) + 2;
            }
        }
    }
    std::cout << "[PROVEN CYCLES] open inductive steps: " << openSteps << " of " << total << '\n';
    CHECK(openSteps <= total / 10);
}

TEST_CASE("Every depth around a failure gives the right verdict", "[proven_cycles][positions]") {
    for (const Family& f : kFamilies) {
        const TransitionSystem ts = convertInline(source(f, "plain"));
        for (uint32_t depth = 0; depth <= kLastCycle + 2; ++depth) {
            for (const char* name : {"a0", "a3", "a5", "c0", "c3", "c5"}) {
                INFO(f.name << " " << name << " at depth " << depth);
                const auto rep = check(ts, {.depth = depth, .property = name});
                REQUIRE(rep.results.size() == 1);
                const auto& res = rep.results[0];
                const auto cycle = static_cast<uint32_t>(name[1] - '0');
                const bool found =
                    res.status == CheckStatus::Fail || res.status == CheckStatus::Covered;
                CHECK(found == (cycle < depth));
                CHECK(res.status != CheckStatus::Unknown);
                if (found)
                    CHECK(res.cex->failCycle == cycle);
            }
        }
    }
}

TEST_CASE("Spacer rebuilds traces before and beyond the depth", "[proven_cycles][spacer]") {
    // Spacer itself is slow on products of signals, so these families are linear.
    for (const Family& f : kFamilies) {
        if (std::string(f.name) != "counter" && std::string(f.name) != "linear")
            continue;
        const TransitionSystem ts = convertInline(source(f, "plain"));
        for (const bool coi : {true, false}) {
            for (const uint32_t depth : {1u, 3u}) {
                INFO(f.name << " coi=" << coi << " depth=" << depth);
                const auto rep =
                    check(ts, {.depth = depth, .engine = Engine::Spacer, .enableCoi = coi});
                for (const auto& res : rep.results) {
                    INFO(res.name << ": " << toString(res.status) << " " << res.detail);
                    if (res.name.ends_with("never")) {
                        CHECK(res.status ==
                              (res.isCover() ? CheckStatus::Unreachable : CheckStatus::Proven));
                        continue;
                    }
                    REQUIRE(res.status ==
                            (res.isCover() ? CheckStatus::Covered : CheckStatus::Fail));
                    CHECK(res.cex->failCycle == static_cast<uint32_t>(res.name[1] - '0'));
                    validateTrace(ts, res);
                }
            }
        }
    }
}

TEST_CASE("Proven cycles do not hide failures of other properties", "[proven_cycles][shared]") {
    // Without COI, all properties share one solver, so the facts about one are there for all.
    const TransitionSystem ts = convertInline(R"(
        module m(input logic clk, input real g, input logic en);
          real v = 1.0;
          always_ff @(posedge clk) v <= v * g;
          always_comb assume (g >= 0.5 && g <= 2.0);
          default clocking @(posedge clk); endclocking
          a_low:    assert property (v > 0.1);        // fails in cycle 4
          a_wide:   assert property (v <= 16.0);      // holds up to the depth
          a_tight:  assert property (v < 8.0);        // fails in cycle 3, follows for most cycles
          a_same:   assert property (v < 8.0);
          a_not:    assert property (!(v >= 8.0));
          a_en:     assert property (disable iff (!en) v < 4.0);
          a_dis:    assert property (disable iff (en) v < 4.0);
          a_first:  assert property (v != 1.0);       // fails in cycle 0
          c_high:   cover property (v >= 16.0);       // hit in cycle 4
          c_higher: cover property (v > 16.0);        // not up to the depth
        endmodule)");
    const std::map<std::string, std::optional<uint32_t>> expected = {
        {"a_low", 4},  {"a_wide", {}}, {"a_tight", 3}, {"a_same", 3},   {"a_not", 3},
        {"a_en", 2},   {"a_dis", 2},   {"a_first", 0}, {"c_high", 4}, {"c_higher", {}},
    };
    auto compare = [&](TransitionSystem system, const CheckOptions& opts) {
        const auto rep = check(system, opts);
        REQUIRE(rep.results.size() == system.properties.size() - 1);
        for (const auto& res : rep.results) {
            INFO(res.name << ": " << toString(res.status) << " " << res.detail);
            const auto cycle = expected.at(res.name);
            CHECK(res.status == (res.isCover()
                                     ? (cycle ? CheckStatus::Covered : CheckStatus::Unreachable)
                                     : (cycle ? CheckStatus::Fail : CheckStatus::Pass)));
            if (cycle && res.cex) {
                CHECK(res.cex->failCycle == *cycle);
                validateTrace(system, res);
            }
        }
    };
    TransitionSystem reversed = ts;
    std::ranges::reverse(reversed.properties);
    for (const bool coi : {true, false}) {
        for (const uint32_t jobs : {1u, 4u}) {
            INFO("coi=" << coi << " jobs=" << jobs);
            compare(ts, {.depth = 5, .enableCoi = coi, .jobs = jobs});
            compare(reversed, {.depth = 5, .enableCoi = coi, .jobs = jobs});
        }
    }
    // Alone, each property gets the same answer.
    for (const auto& [name, cycle] : expected) {
        const auto rep = check(ts, {.depth = 5, .property = name, .enableCoi = false});
        INFO(name);
        REQUIRE(rep.results.size() == 1);
        CHECK(rep.results[0].cex.has_value() == cycle.has_value());
        if (cycle && rep.results[0].cex)
            CHECK(rep.results[0].cex->failCycle == *cycle);
    }
}

TEST_CASE("Proven cycles leave vacuity results alone", "[proven_cycles][vacuity]") {
    const TransitionSystem ts = convertInline(R"(
        module m(input logic clk, input real g);
          logic [3:0] n = 0; real v = 1.0;
          always_ff @(posedge clk) begin if (n < 9) n <= n + 1; v <= v * g; end
          always_comb assume (g >= 0.5 && g <= 2.0);
          default clocking @(posedge clk); endclocking
          a_first: assert property (n == 0 |-> v == 1.0);
          a_late:  assert property (n == 3 |-> v <= 8.0);
          a_real:  assert property (v >= 8.0 |-> n >= 3);
          a_dead:  assert property (n == 12 |-> v < 0.0);
          a_deep:  assert property (n == 7 |-> v <= 128.0);
        endmodule)");
    const std::map<std::string, bool> vacuous = {
        {"a_first", false}, {"a_late", false}, {"a_real", false},
        {"a_dead", true},   {"a_deep", true},
    };
    for (const Engine engine : {Engine::Bmc, Engine::KInduction}) {
        for (const bool coi : {true, false}) {
            const auto rep = check(ts, {.depth = 5, .engine = engine, .enableCoi = coi,
                                        .rlimit = 20'000'000});
            REQUIRE(rep.results.size() == vacuous.size());
            for (const auto& res : rep.results) {
                INFO(toString(engine) << " coi=" << coi << " " << res.name << " "
                                      << toString(res.status) << " " << res.detail);
                CHECK((res.status == CheckStatus::Pass || res.status == CheckStatus::Proven));
                CHECK(res.vacuous == vacuous.at(res.name));
                CHECK_FALSE(res.vacuityUnknown);
            }
        }
    }
    const auto vac = VacuityChecker(ts).check({.depth = 5});
    for (const auto& pv : vac.properties) {
        INFO(pv.name);
        CHECK(pv.triggered == !vacuous.at(pv.name));
        if (pv.name == "a_late" || pv.name == "a_real")
            CHECK(pv.firstTriggerCycle == 3u);
    }
}

TEST_CASE("Proven cycles do not hide contradictory assumptions", "[proven_cycles][vacuity]") {
    // The assumptions contradict each other from cycle `at` on.
    for (uint32_t at = 0; at <= 5; ++at) {
        const TransitionSystem ts = convertInline(R"(
            module m(input logic clk, input real g);
              logic [3:0] n = 0; real v = 1.0;
              always_ff @(posedge clk) begin if (n < 9) n <= n + 1; v <= v * g; end
              always_comb assume (g >= 1.5 && g <= 2.0);
              always_comb assume (n < )" + std::to_string(at) + R"();
              a_hold: assert property (@(posedge clk) v >= 1.0);
              a_two:  assert property (@(posedge clk) v < 4.0);
            endmodule)");
        for (const Engine engine : {Engine::Bmc, Engine::KInduction}) {
            for (const bool coi : {true, false}) {
                INFO("conflict at " << at << " " << toString(engine) << " coi=" << coi);
                const auto rep = check(ts, {.depth = 5, .engine = engine, .enableCoi = coi});
                CHECK(rep.assumptionsConsistent == (at >= 5));
                CHECK(rep.assumeConflictCycle == (at < 5 ? std::optional(at) : std::nullopt));
                for (const auto& res : rep.results) {
                    INFO(res.name << " " << toString(res.status));
                    CHECK((res.status == CheckStatus::Fail) == (res.name == "a_two" && at > 2));
                }
            }
        }
    }
}

TEST_CASE("Cycles of several clocks are searched in full", "[proven_cycles][multiclock]") {
    const std::string sv = R"(
        module m(input logic clk_a, input logic clk_b, input real g);
          real v = 1.0, w = 1.0;
          always @(posedge clk_a) v <= v * g;
          always @(posedge clk_b) w <= v;
          always_comb assume (g >= 0.5 && g <= 2.0);
          always_comb begin
            a_v2: assert (v < 2.0);
            a_v4: assert (v < 4.0);
            a_w2: assert (w < 2.0);
            a_w4: assert (w < 4.0);
            a_ok: assert (v > 0.0);
          end
        endmodule)";
    const TransitionSystem ts = convertInline(sv, {}, {.multiClock = true});
    for (const bool coi : {true, false}) {
        const auto rep = check(ts, {.depth = 8, .enableCoi = coi});
        REQUIRE(rep.results.size() == 5);
        for (const auto& res : rep.results) {
            INFO(res.name << " coi=" << coi << " " << toString(res.status));
            if (res.name == "a_ok") {
                CHECK(res.status == CheckStatus::Pass);
                continue;
            }
            REQUIRE(res.status == CheckStatus::Fail);
            validateTrace(ts, res);
            // No shorter search finds it, and the shortest sufficient one finds the same cycle.
            const uint32_t cycle = res.cex->failCycle;
            const auto below = check(ts, {.depth = cycle, .property = res.name});
            CHECK(below.results.at(0).status == CheckStatus::Pass);
            const auto exact = check(ts, {.depth = cycle + 1, .property = res.name});
            REQUIRE(exact.results.at(0).cex.has_value());
            CHECK(exact.results[0].cex->failCycle == cycle);
        }
    }
}

TEST_CASE("A solver that gives up reports no verdict", "[proven_cycles][limits]") {
    const TransitionSystem ts = convertInline(R"(
        module m(input logic clk, input real g);
          real v = 1.0; logic [3:0] n = 0;
          always_ff @(posedge clk) begin v <= v * g + 0.125 * g * g; if (n < 9) n <= n + 1; end
          always_comb assume (g >= 0.5 && g <= 2.0);
          a_hard: assert property (@(posedge clk) v * v * v + g * g != 7.25);
          a_easy: assert property (@(posedge clk) n < 2);
        endmodule)");
    for (const Engine engine : {Engine::Bmc, Engine::KInduction}) {
        for (const bool coi : {true, false}) {
            INFO(toString(engine) << " coi=" << coi);
            const auto rep =
                check(ts, {.depth = 4, .engine = engine, .enableCoi = coi, .rlimit = 50});
            for (const auto& res : rep.results) {
                INFO(res.name << " " << toString(res.status) << " " << res.detail);
                // Nothing may pass that was not decided.
                CHECK(res.status != CheckStatus::Pass);
                CHECK(res.status != CheckStatus::Proven);
            }
        }
    }
}

TEST_CASE("Products of signals stay within reach", "[proven_cycles][nonlinear]") {
    // Without the proven cycles, each of these needs far more than the limit. It counts solver
    // steps, so the result does not depend on the machine.
    struct Design {
        const char* name;
        uint32_t depth;
        const char* body;
    };
    const Design designs[] = {
        {"squarelaw", 10, R"(
           real v = 0.0;
           always_ff @(posedge clk) v <= v + 0.1 * (x - v * v);
           always_comb assume (x >= 0.0 && x <= 1.0);
           a: assert property (@(posedge clk) v >= 0.0 && v <= 1.0);)"},
        {"varfilter", 16, R"(
           real v = 0.0;
           always_ff @(posedge clk) v <= v + k * (x - v);
           always_comb assume (x >= 0.0 && x <= 1.0 && k >= 0.01 && k <= 0.5);
           a: assert property (@(posedge clk) v >= 0.0 && v <= 1.0);)"},
        {"leaky", 12, R"(
           real v = 1.0;
           always_ff @(posedge clk) v <= v * k + (1.0 - k) * x;
           always_comb assume (x >= 0.0 && x <= 1.0 && k >= 0.0 && k <= 1.0);
           a: assert property (@(posedge clk) v >= 0.0 && v <= 1.0);)"},
    };
    for (const Design& d : designs) {
        const TransitionSystem ts = convertInline(
            std::string("module m(input logic clk, input real x, input real k);") + d.body +
            "\nendmodule");
        for (const bool coi : {true, false}) {
            INFO(d.name << " coi=" << coi);
            const auto rep =
                check(ts, {.depth = d.depth, .enableCoi = coi, .rlimit = 3'000'000});
            INFO(rep.results.at(0).detail);
            CHECK(rep.results[0].status == CheckStatus::Pass);
        }
    }
}

// ---- Random nonlinear systems against exhaustive search ----------------------------------------

namespace {

/// Random systems of real and bit-vector registers with products and quotients. All inputs are
/// bits, so every reachable value is a rational number that can be enumerated.
class RealSystemGen {
public:
    explicit RealSystemGen(uint64_t seed) : rng_(seed) {}

    TransitionSystem generate() {
        TransitionSystem ts;
        ts.top = "random_real_system";
        for (const char* name : {"in0", "in1"})
            bits_.push_back(ts.addSignal(
                {.name = name, .sort = Sort::boolean(), .kind = SignalKind::Input}));
        cnt_ = ts.addSignal({.name = "cnt", .sort = Sort::bv(3), .kind = SignalKind::State});
        ts.signals[cnt_].init = mkBV(0, 3);
        ts.signals[cnt_].next = mkExpr(Op::Add, Sort::bv(3), {ts.ref(cnt_), mkBV(1, 3)});
        for (const char* name : {"x", "y"})
            reals_.push_back(
                ts.addSignal({.name = name, .sort = Sort::real(), .kind = SignalKind::State}));
        const auto z = ts.addSignal({.name = "z", .sort = Sort::real(), .kind = SignalKind::Wire});
        ts.signals[z].def = expr(ts, 1);
        const std::vector<SignalId> states = reals_;
        reals_.push_back(z);
        const auto r = ts.addSignal({.name = "r", .sort = Sort::bv(4, true),
                                     .kind = SignalKind::Wire});
        ts.signals[r].def =
            mkExpr(pick(2) ? Op::RealToIntRound : Op::RealToIntTrunc, Sort::bv(4, true),
                   {ts.ref(z)});
        for (const SignalId id : states) {
            ts.signals[id].init = constant();
            // Within bounds, and of a low degree, so that the numbers stay small.
            const auto next = expr(ts, 1);
            ts.signals[id].next =
                mkIte(cmp(Op::Gt, next, mkReal("4")), mkReal("4"),
                      mkIte(cmp(Op::Lt, next, mkReal("-4")), mkReal("-4"), next));
        }
        auto add = [&](Property::Kind kind, std::string name, ExprPtr cond, ExprPtr ant) {
            ts.properties.push_back({.kind = kind,
                                     .name = std::move(name),
                                     .cond = std::move(cond),
                                     .enable = pick(4) ? mkTrue() : boolean(ts),
                                     .antecedent = std::move(ant)});
        };
        if (pick(3) == 0)
            add(Property::Kind::Assume, "m0", mkOr(boolean(ts), boolean(ts)), nullptr);
        for (int i = 0; i < 4; ++i) {
            // Conditions on the counter move the first failure away from cycle 0.
            const auto ant = mkExpr(pick(2) ? Op::Eq : Op::Ge, Sort::boolean(),
                                    {ts.ref(cnt_), mkBV(pick(4), 3)});
            auto cond = boolean(ts);
            if (pick(3) == 0)
                cond = mkExpr(Op::Ne, Sort::boolean(),
                              {ts.ref(r), mkBV(rng_() & 15, 4, true)});
            add(Property::Kind::Assert, "a" + std::to_string(i), mkImplies(ant, cond), ant);
        }
        for (int i = 0; i < 2; ++i)
            add(Property::Kind::Cover, "c" + std::to_string(i),
                mkAnd(boolean(ts), boolean(ts)), nullptr);
        return ts;
    }

private:
    int pick(int n) { return static_cast<int>(rng_() % static_cast<unsigned>(n)); }
    static ExprPtr cmp(Op op, const ExprPtr& l, const ExprPtr& r) {
        return mkExpr(op, Sort::boolean(), {l, r});
    }
    static ExprPtr bin(Op op, const ExprPtr& l, const ExprPtr& r) {
        return mkExpr(op, Sort::real(), {l, r});
    }
    ExprPtr constant() {
        static constexpr const char* kValues[] = {"-2", "-1", "-1/2", "0", "1/2", "1", "3/2", "2"};
        return mkReal(kValues[pick(8)]);
    }
    ExprPtr leaf(const TransitionSystem& ts) {
        switch (pick(5)) {
            case 0: return constant();
            case 1: return mkIte(ts.ref(bits_[pick(2)]), constant(), constant());
            case 2: return mkExpr(Op::IntToReal, Sort::real(), {ts.ref(cnt_)});
            default: return ts.ref(reals_[static_cast<size_t>(pick(int(reals_.size())))]);
        }
    }
    ExprPtr expr(const TransitionSystem& ts, int depth) {
        if (depth == 0)
            return leaf(ts);
        const auto l = expr(ts, depth - 1), r = expr(ts, depth - 1);
        switch (pick(8)) {
            case 0: return bin(Op::Add, l, r);
            case 1: return bin(Op::Sub, l, r);
            case 2: return mkIte(ts.ref(bits_[pick(2)]), l, r);
            case 3: // The denominator is at least 1.
                return bin(Op::Div, l, bin(Op::Add, bin(Op::Mul, r, r), mkReal("1")));
            case 4: return bin(Op::Mul, l, l);
            default: return bin(Op::Mul, l, r);
        }
    }
    ExprPtr boolean(const TransitionSystem& ts) {
        static constexpr Op kOps[] = {Op::Lt, Op::Le, Op::Gt, Op::Ge, Op::Ne, Op::Eq};
        const auto c = cmp(kOps[pick(6)], expr(ts, 1), expr(ts, 1));
        return pick(3) ? c : mkOr(c, ts.ref(bits_[pick(2)]));
    }

    std::mt19937_64 rng_;
    std::vector<SignalId> bits_, reals_;
    SignalId cnt_ = 0;
};

TraceValue toTrace(const ExactVal& v) {
    if (v.sort.isReal())
        return TraceValue::real(v.real.str(), 0.0);
    std::string text;
    for (size_t i = v.bits.size(); i-- > 0;)
        text.push_back(v.bits[i] ? '1' : '0');
    return TraceValue::bv(text);
}

struct Truth {
    std::vector<std::optional<uint32_t>> firstHit, firstTrigger;
    std::optional<uint32_t> conflict;
};

/// Follows every input sequence.
Truth enumerate(const TransitionSystem& ts, uint32_t depth) {
    const TraceValidator exact(ts);
    auto value = [&](const ExprPtr& e, const TraceCycle& row) {
        const auto v = exact.eval(e, row);
        REQUIRE(v.has_value());
        return *v;
    };
    TraceCycle start{0, std::vector<TraceValue>(ts.signals.size())};
    for (SignalId id = 0; id < ts.signals.size(); ++id) {
        if (ts.signals[id].kind == SignalKind::State)
            start.values[id] = toTrace(value(ts.signals[id].init, start));
    }
    Truth out;
    out.firstHit.resize(ts.properties.size());
    out.firstTrigger.resize(ts.properties.size());
    std::map<std::string, TraceCycle> layer{{"", start}};
    for (uint32_t t = 0; t < depth; ++t) {
        std::map<std::string, TraceCycle> next;
        for (auto& [key, row] : layer) {
            for (int in = 0; in < 4; ++in) {
                TraceCycle now = row;
                now.values[0] = TraceValue::bv(in & 1 ? "1" : "0");
                now.values[1] = TraceValue::bv(in & 2 ? "1" : "0");
                for (SignalId id = 0; id < ts.signals.size(); ++id) {
                    if (ts.signals[id].kind == SignalKind::Wire)
                        now.values[id] = toTrace(value(ts.signals[id].def, now));
                }
                const bool legal = std::ranges::all_of(ts.properties, [&](const Property& p) {
                    return p.kind != Property::Kind::Assume || !value(p.enable, now).toBool() ||
                           value(p.cond, now).toBool();
                });
                if (!legal)
                    continue;
                for (size_t i = 0; i < ts.properties.size(); ++i) {
                    const Property& p = ts.properties[i];
                    if (p.kind == Property::Kind::Assume || !value(p.enable, now).toBool())
                        continue;
                    if (!out.firstTrigger[i] && value(p.antecedent, now).toBool())
                        out.firstTrigger[i] = t;
                    const bool wanted = p.kind == Property::Kind::Cover;
                    if (!out.firstHit[i] && value(p.cond, now).toBool() == wanted)
                        out.firstHit[i] = t;
                }
                TraceCycle after{t + 1, std::vector<TraceValue>(ts.signals.size())};
                std::string state;
                for (SignalId id = 0; id < ts.signals.size(); ++id) {
                    if (ts.signals[id].kind != SignalKind::State)
                        continue;
                    after.values[id] = toTrace(value(ts.signals[id].next, now));
                    state += after.values[id].rational + after.values[id].bits + ";";
                }
                next.emplace(std::move(state), std::move(after));
            }
        }
        if (next.empty()) {
            out.conflict = t;
            break;
        }
        layer = std::move(next);
    }
    return out;
}

} // namespace

TEST_CASE("Random nonlinear systems agree with exhaustive search", "[proven_cycles][oracle]") {
    constexpr uint32_t kBound = 4;
    int failed = 0, late = 0, held = 0, unknown = 0, conflicts = 0, total = 0;
    for (uint64_t seed = 1; seed <= 30; ++seed) {
        const TransitionSystem ts = RealSystemGen(seed).generate();
        const Truth truth = enumerate(ts, kBound);
        TransitionSystem simplified = ts;
        simplify(simplified);
        INFO("seed " << seed << "\n" << IrPrinter(ts).dump());
        conflicts += truth.conflict.has_value();
        struct Run {
            Engine engine;
            bool coi;
            uint32_t jobs;
        };
        for (const Run& run : {Run{Engine::Bmc, true, 1}, Run{Engine::Bmc, false, 1},
                               Run{Engine::Bmc, true, 3}, Run{Engine::KInduction, true, 1},
                               Run{Engine::KInduction, false, 1}}) {
            const TransitionSystem& used = seed % 2 == 0 ? ts : simplified;
            const CheckReport rep = check(used, {.depth = kBound,
                                                 .engine = run.engine,
                                                 .enableCoi = run.coi,
                                                 .rlimit = 3'000'000,
                                                 .jobs = run.jobs});
            INFO(toString(run.engine) << " coi=" << run.coi << " jobs=" << run.jobs);
            CHECK(rep.assumeConflictCycle == truth.conflict);
            size_t r = 0;
            for (size_t i = 0; i < ts.properties.size(); ++i) {
                if (ts.properties[i].kind == Property::Kind::Assume)
                    continue;
                const PropertyResult& res = rep.results.at(r++);
                INFO(res.name << ": " << toString(res.status) << " " << res.detail);
                REQUIRE(res.name == ts.properties[i].name);
                ++total;
                if (res.status == CheckStatus::Unknown) {
                    ++unknown;
                    continue;
                }
                const bool hit =
                    res.status == CheckStatus::Fail || res.status == CheckStatus::Covered;
                CHECK(hit == truth.firstHit[i].has_value());
                if (hit && truth.firstHit[i]) {
                    CHECK(res.cex->failCycle == *truth.firstHit[i]);
                    validateTrace(used, res);
                    ++failed;
                    late += res.cex->failCycle > 0;
                } else {
                    ++held;
                    if (!res.isCover() && !res.vacuityUnknown)
                        CHECK(res.vacuous == !truth.firstTrigger[i].has_value());
                }
            }
        }
    }
    std::cout << "[NONLINEAR ORACLE] results=" << total << " failed=" << failed << " late=" << late
              << " held=" << held << " unknown=" << unknown << " conflicts=" << conflicts << '\n';
    // Guards against a generator that produces only trivial systems, and against giving up.
    CHECK(late >= 100);
    CHECK(held >= 250);
    CHECK(unknown <= total / 50);
}
