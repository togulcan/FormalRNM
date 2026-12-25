// SPDX-License-Identifier: MIT
//
// Traces with irrational numbers, which only products of signals produce. Expected values come
// from std::sqrt, whose result is the double nearest to the exact root.

#include "bmc.hpp"
#include "float_replay.hpp"
#include "frontend_test_helpers.hpp"
#include "ir_simplify.hpp"
#include "model_checker.hpp"
#include "vacuity.hpp"
#include "vcd.hpp"

#include <catch2/catch_test_macros.hpp>
#include <z3++.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;

namespace {

const double kSqrt2 = std::sqrt(2.0);

bool isNear(double value, double expected, double tolerance = 1e-12) {
    return std::abs(value - expected) <= tolerance * std::max(1.0, std::abs(expected));
}

class Trace {
public:
    Trace(const TransitionSystem& ts, const Counterexample& cex) : ts_(ts), cex_(cex) {}

    const TraceValue& at(const std::string& name, uint32_t cycle = 0) const {
        const auto id = ts_.find(name);
        REQUIRE(id.has_value());
        return cex_.cycles.at(cycle).values.at(*id);
    }
    double real(const std::string& name, uint32_t cycle = 0) const {
        return at(name, cycle).approx;
    }
    uint64_t bits(const std::string& name, uint32_t cycle = 0) const {
        const auto v = at(name, cycle).asUint64();
        REQUIRE(v.has_value());
        return *v;
    }

private:
    const TransitionSystem& ts_;
    const Counterexample& cex_;
};

/// Every signal of a trace has a value, and nothing went wrong while it was rebuilt.
void checkComplete(const TransitionSystem& ts, const Counterexample& cex) {
    CHECK(cex.warning == "");
    CHECK_FALSE(cex.hasUnknownSignals);
    REQUIRE(cex.cycles.size() == cex.failCycle + 1);
    for (const auto& row : cex.cycles) {
        REQUIRE(row.values.size() == ts.signals.size());
        for (SignalId id = 0; id < ts.signals.size(); ++id) {
            const TraceValue& v = row.values[id];
            INFO(ts.signals[id].name << " = " << v.str() << " in cycle " << row.cycle);
            CHECK_FALSE(v.isUnknown());
            if (!v.isReal())
                continue;
            CHECK(std::isfinite(v.approx));
            CHECK(v.str().find("root-obj") == std::string::npos);
            CHECK((v.str().find("irrational") != std::string::npos) == v.isIrrational());
        }
    }
    std::ostringstream vcd;
    writeVcd(vcd, ts, cex, /*includeMonitors=*/true);
    CHECK(vcd.str().find("root-obj") == std::string::npos);
}

enum class Ways : uint8_t {
    Usual,      ///< BMC and k-induction, with and without COI.
    WithSpacer, ///< Also Spacer.
    OnlyCoi,    ///< Only with COI, if the search for all signals at once takes too long.
};

/// Checks the only property of `sv` in every way, and passes each trace to `inspect`.
template <typename Fn>
void forEachTrace(const std::string& sv, uint32_t depth, CheckStatus status, Fn&& inspect,
                  Ways ways = Ways::Usual) {
    const TransitionSystem raw = convertInline(sv);
    TransitionSystem simplified = raw;
    simplify(simplified);
    for (const TransitionSystem* ts : {&raw, static_cast<const TransitionSystem*>(&simplified)}) {
        for (const Engine engine : {Engine::Bmc, Engine::KInduction, Engine::Spacer}) {
            if (engine == Engine::Spacer && ways != Ways::WithSpacer)
                continue;
            for (const bool coi : {true, false}) {
                if (!coi && ways == Ways::OnlyCoi)
                    continue;
                INFO(toString(engine) << " coi=" << coi << " simplified=" << (ts != &raw));
                const auto rep = check(*ts, {.depth = depth, .engine = engine, .enableCoi = coi});
                REQUIRE(rep.results.size() == 1);
                const auto& res = rep.results[0];
                INFO(res.detail);
                REQUIRE(res.status == status);
                REQUIRE(res.cex.has_value());
                checkComplete(*ts, *res.cex);
                inspect(Trace(*ts, *res.cex), *res.cex);
            }
        }
    }
}

/// Asks Z3 whether the exact text of `v` satisfies `condition`, which is about `v`.
bool satisfies(const TraceValue& v, const std::string& condition) {
    z3::context ctx;
    z3::solver solver(ctx);
    solver.from_string(("(declare-const v Real)(assert (= v " + v.rational + "))(assert " +
                        condition + ")").c_str());
    return solver.check() == z3::sat;
}

} // namespace

TEST_CASE("Square roots are exact and have the nearest double", "[irrational][value]") {
    for (int c = 1; c <= 40; ++c) {
        const double root = std::sqrt(c);
        const bool irrational = root != std::floor(root);
        for (const bool negative : {false, true}) {
            const std::string text = std::to_string(c);
            const TransitionSystem ts = convertInline(
                "module m(input real x);\n always_comb assume (x " +
                std::string(negative ? "<" : ">") + " 0.0);\n always_comb a: assert (x * x != " +
                text + ".0);\nendmodule");
            const auto rep = check(ts, {.depth = 1});
            INFO("root of " << c << (negative ? ", negative" : ""));
            REQUIRE(rep.results.at(0).status == CheckStatus::Fail);
            const auto& v = rep.results[0].cex->cycles.at(0).values.at(0);
            CHECK(v.approx == (negative ? -root : root)); // to the last bit
            CHECK(v.isIrrational() == irrational);
            CHECK(satisfies(v, "(= (* v v) " + text + ")"));
            CHECK(satisfies(v, negative ? "(< v 0)" : "(> v 0)"));
            if (!irrational)
                CHECK(v.str() == (negative ? "-" : "") + std::to_string(int(root)));
        }
    }
}

TEST_CASE("Roots outside the usual range have the nearest double", "[irrational][value]") {
    // x * x == c, with exact decimals that no `real` literal could hold.
    auto root = [](const std::string& c, bool negative) {
        TransitionSystem ts;
        ts.top = "range";
        const auto x = ts.ref(
            ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::Input}));
        auto cmp = [](Op op, const ExprPtr& l, const ExprPtr& r) {
            return mkExpr(op, Sort::boolean(), {l, r});
        };
        ts.properties.push_back({.kind = Property::Kind::Assume, .name = "sign",
                                 .cond = cmp(negative ? Op::Lt : Op::Gt, x, mkReal("0")),
                                 .enable = mkTrue()});
        ts.properties.push_back({.kind = Property::Kind::Assert, .name = "a",
                                 .cond = cmp(Op::Ne, mkExpr(Op::Mul, Sort::real(), {x, x}),
                                             mkReal(c)),
                                 .enable = mkTrue()});
        const auto rep = check(ts, {.depth = 1});
        REQUIRE(rep.results.at(0).status == CheckStatus::Fail);
        const auto v = rep.results[0].cex->cycles.at(0).values.at(0);
        CHECK(v.isIrrational());
        return v.approx;
    };
    auto big = [](int zeros) { return "2" + std::string(static_cast<size_t>(zeros), '0'); };
    auto small = [&](int zeros) { return "2/1" + std::string(static_cast<size_t>(zeros), '0'); };
    for (const bool negative : {false, true}) {
        const double sign = negative ? -1.0 : 1.0;
        INFO("negative " << negative);
        CHECK(root(big(20), negative) == sign * 1.4142135623730950488e10);
        CHECK(root(big(100), negative) == sign * 1.4142135623730950488e50);
        CHECK(root(big(600), negative) == sign * 1.4142135623730950488e300);
        CHECK(root(small(20), negative) == sign * 1.4142135623730950488e-10);
        CHECK(root(small(100), negative) == sign * 1.4142135623730950488e-50);
        CHECK(root(small(600), negative) == sign * 1.4142135623730950488e-300);
        CHECK(root(small(640), negative) == sign * 1.4142135623730950488e-320); // subnormal
        CHECK(root(small(800), negative) == 0.0);
        CHECK(root(small(1200), negative) == 0.0);
        CHECK(root(big(800), negative) == sign * std::numeric_limits<double>::infinity());
    }
}

TEST_CASE("Roots of higher degree are exact", "[irrational][value]") {
    struct Case {
        const char* assertion;
        const char* condition; ///< The same equation about the exact value.
        double value;
    };
    const Case cases[] = {
        {"x * x * x != 2.0", "(= (* v v v) 2)", std::cbrt(2.0)},
        {"x * x * x != -5.0", "(= (* v v v) (- 5))", -std::cbrt(5.0)},
        {"x * x * x * x * x != 7.0", "(= (* v v v v v) 7)", std::pow(7.0, 0.2)},
        {"x * x - x != 1.0 || x < 0.0", "(and (= (- (* v v) v) 1) (> v 0))",
         (1.0 + std::sqrt(5.0)) / 2.0},
        {"x * x - x != 1.0 || x > 0.0", "(and (= (- (* v v) v) 1) (< v 0))",
         (1.0 - std::sqrt(5.0)) / 2.0},
        {"x * x * x - x != 1.0", "(= (- (* v v v) v) 1)", 1.3247179572447460260},
        {"x * x != 0.1 || x < 0.0", "(and (= (* v v) (/ 1 10)) (> v 0))", std::sqrt(0.1)},
        {"x ** 4 - 10.0 * x ** 2 + 1.0 != 0.0 || x < 3.0",
         "(and (= (+ (- (* v v v v) (* 10 v v)) 1) 0) (> v 3))", kSqrt2 + std::sqrt(3.0)},
    };
    for (const Case& c : cases) {
        INFO(c.assertion);
        const TransitionSystem ts =
            convertInline("module m(input real x);\n always_comb a: assert (" +
                          std::string(c.assertion) + ");\nendmodule");
        const auto rep = check(ts, {.depth = 1});
        REQUIRE(rep.results.at(0).status == CheckStatus::Fail);
        const auto& v = rep.results[0].cex->cycles.at(0).values.at(0);
        CHECK(v.isIrrational());
        CHECK(isNear(v.approx, c.value, 1e-15));
        CHECK(satisfies(v, c.condition));
    }
}

TEST_CASE("Signals outside the cone follow irrational ones", "[irrational][coi]") {
    // None of the signals but x matters for the assertion, so all others are rebuilt from it.
    forEachTrace(R"(
        module m(input logic clk, input real x, input real free, input logic [3:0] n);
          real line, square, inverse, sum, chosen, back;
          logic above; logic [3:0] n1; int trunc, round;
          always_comb begin
            line = 3.0 * x + 1.0;
            square = x * x;          // rational again
            inverse = 1.0 / x;
            sum = x + $itor(n);
            above = x > 1.4142;
            chosen = above ? x : free;
            back = line - 3.0 * x;   // rational again
            n1 = n + 1;
            trunc = $rtoi(100.0 * x);
            round = -100.0 * x;
          end
          always_comb assume (x > 0.0);
          a: assert property (@(posedge clk) x * x != 2.0);
        endmodule)", 2, CheckStatus::Fail, [](const Trace& t, const Counterexample& cex) {
        CHECK(cex.failCycle == 0);
        CHECK(t.real("x") == kSqrt2);
        CHECK(isNear(t.real("line"), 3.0 * kSqrt2 + 1.0));
        CHECK(t.at("line").isIrrational());
        CHECK(t.at("square").str() == "2");
        CHECK(isNear(t.real("inverse"), 1.0 / kSqrt2));
        CHECK(isNear(t.real("sum"), kSqrt2 + static_cast<double>(t.bits("n"))));
        CHECK(t.bits("above") == 1);
        CHECK(t.at("chosen").rational == t.at("x").rational);
        CHECK(t.at("back").str() == "1");
        CHECK(t.bits("n1") == ((t.bits("n") + 1) & 15));
        CHECK(t.bits("trunc") == 141);
        CHECK(static_cast<int32_t>(t.bits("round")) == -141);
    });
}

TEST_CASE("Many conversions of irrational numbers", "[irrational][coi]") {
    // Rebuilding must not search for values of the free inputs, which takes too long here.
    std::string decls, body;
    for (int i = 0; i < 12; ++i) {
        const std::string n = std::to_string(i);
        decls += "  input logic [5:0] n" + n + ",\n";
        body += "real r" + n + "; int t" + n + ", o" + n + ";\n" +
                "always_comb begin r" + n + " = x * " + std::to_string(i + 1) +
                ".0 / 7.0 + $itor(n" + n + "); t" + n + " = $rtoi(r" + n + "); o" + n + " = r" +
                n + "; end\n";
    }
    forEachTrace("module m(input logic clk,\n" + decls + "  input real x);\n" + body + R"(
          logic [15:0] mixed, quotient; real unset; logic [7:0] unsetBits;
          always_ff @(posedge clk) begin unset <= unset + x; unsetBits <= unsetBits + 1; end
          always_comb mixed = 16'(t11) * 16'd77 + 16'(n0);
          always_comb quotient = mixed / 16'(t0); // may divide by zero
          always_comb assume (x > 0.0);
          a: assert property (@(posedge clk) x * x != 2.0);
        endmodule)", 2, CheckStatus::Fail, [](const Trace& t, const Counterexample&) {
        for (int i = 0; i < 12; ++i) {
            const std::string n = std::to_string(i);
            const double r = kSqrt2 * (i + 1) / 7.0 + static_cast<double>(t.bits("n" + n));
            CHECK(isNear(t.real("r" + n), r));
            CHECK(t.bits("t" + n) == static_cast<uint64_t>(r));
            CHECK(t.bits("o" + n) == static_cast<uint64_t>(std::round(r)));
        }
        CHECK(t.bits("mixed") == ((t.bits("t11") * 77 + t.bits("n0")) & 0xffff));
        if (t.bits("t0") != 0)
            CHECK(t.bits("quotient") == t.bits("mixed") / t.bits("t0"));
    }, Ways::OnlyCoi);
}

TEST_CASE("Registers outside the cone follow irrational ones", "[irrational][coi][state]") {
    forEachTrace(R"(
        module m(input logic clk, input real x, input logic [3:0] n);
          real held = 0.0, older = 0.0, total = 0.5, scaled = 1.0;
          logic [2:0] cnt = 0; logic [3:0] last = 0;
          always_ff @(posedge clk) begin
            held <= x; older <= held; total <= total + x; scaled <= -2.0 * held;
            cnt <= cnt + 1; last <= n;
          end
          always_comb assume (x >= 0.0);
          a: assert property (@(posedge clk) !(cnt == 3 && older * older == 2.0));
        endmodule)", 5, CheckStatus::Fail, [](const Trace& t, const Counterexample& cex) {
        REQUIRE(cex.failCycle == 3);
        CHECK(t.real("x", 1) == kSqrt2);
        CHECK(t.real("held", 2) == kSqrt2);
        CHECK(t.real("older", 3) == kSqrt2);
        CHECK(isNear(t.real("scaled", 3), -2.0 * kSqrt2));
        double total = 0.5;
        for (uint32_t c = 0; c <= 3; ++c) {
            INFO("cycle " << c);
            CHECK(isNear(t.real("total", c), total));
            total += t.real("x", c);
            CHECK(t.bits("cnt", c) == c);
            if (c > 0) {
                CHECK(t.at("held", c).rational == t.at("x", c - 1).rational);
                CHECK(t.at("older", c).rational == t.at("held", c - 1).rational);
                CHECK(t.bits("last", c) == t.bits("n", c - 1));
            }
        }
        // The first values are rational, so traces mix both kinds.
        CHECK(t.at("held", 0).str() == "0");
        CHECK(t.at("total", 0).str() == "0.5");
    });
}

TEST_CASE("An irrational number in the last cycle or in every cycle", "[irrational][state]") {
    SECTION("only the last cycle") {
        forEachTrace(R"(
            module m(input logic clk, input real x);
              logic [2:0] cnt = 0; real twice;
              always_ff @(posedge clk) cnt <= cnt + 1;
              always_comb twice = 2.0 * x;
              always_comb assume (cnt == 4 ? x > 0.0 : x == 0.25);
              a: assert property (@(posedge clk) x * x != 2.0);
            endmodule)", 6, CheckStatus::Fail, [](const Trace& t, const Counterexample& cex) {
            REQUIRE(cex.failCycle == 4);
            for (uint32_t c = 0; c < 4; ++c)
                CHECK(t.at("twice", c).str() == "0.5");
            CHECK(t.real("x", 4) == kSqrt2);
            CHECK(t.real("twice", 4) == 2.0 * kSqrt2);
        });
    }
    SECTION("every cycle") {
        // The initial value is free, and its square must be 2.
        forEachTrace(R"(
            module m(input logic clk);
              real v, mirror; logic [2:0] cnt = 0;
              always_ff @(posedge clk) begin v <= -v; cnt <= cnt + 1; end
              always_comb mirror = 1.0 - v;
              always_comb assume (v * v == 2.0);
              a: assert property (@(posedge clk) !(cnt == 3 && v > 0.0));
            endmodule)", 5, CheckStatus::Fail, [](const Trace& t, const Counterexample& cex) {
            REQUIRE(cex.failCycle == 3);
            for (uint32_t c = 0; c <= 3; ++c) {
                const double v = c % 2 ? kSqrt2 : -kSqrt2;
                CHECK(t.real("v", c) == v);
                CHECK(isNear(t.real("mirror", c), 1.0 - v));
            }
        });
    }
}

TEST_CASE("Several irrational numbers in one trace", "[irrational][coi]") {
    forEachTrace(R"(
        module m(input logic clk, input real x, input real y);
          real sum, product, squares, ratio; logic order;
          always_comb begin
            sum = x + y; product = x * y; squares = x * x + y * y; ratio = x / y; order = x < y;
          end
          always_comb assume (x > 0.0 && y > 0.0);
          a: assert property (@(posedge clk) x * x != 2.0 || y * y != 3.0);
        endmodule)", 1, CheckStatus::Fail, [](const Trace& t, const Counterexample&) {
        CHECK(t.real("x") == kSqrt2);
        CHECK(t.real("y") == std::sqrt(3.0));
        CHECK(isNear(t.real("sum"), kSqrt2 + std::sqrt(3.0)));
        CHECK(isNear(t.real("product"), std::sqrt(6.0)));
        CHECK(t.at("squares").str() == "5");
        CHECK(isNear(t.real("ratio"), std::sqrt(2.0 / 3.0)));
        CHECK(t.bits("order") == 1);
    });
}

TEST_CASE("Pruned signals can be irrational on their own", "[irrational][coi]") {
    // Assumptions are never pruned, so x keeps its value even if no assertion reads it.
    forEachTrace(R"(
        module m(input logic clk, input real x, input logic [3:0] n);
          real twice;
          always_comb twice = 2.0 * x;
          always_comb assume (x * x == 2.0 && x < 0.0);
          a: assert property (@(posedge clk) n != 4'd3);
        endmodule)", 1, CheckStatus::Fail, [](const Trace& t, const Counterexample&) {
        CHECK(t.bits("n") == 3);
        CHECK(t.real("x") == -kSqrt2);
        CHECK(t.real("twice") == -2.0 * kSqrt2);
    });
}

TEST_CASE("Covers and Spacer show irrational numbers", "[irrational][cover]") {
    forEachTrace(R"(
        module m(input logic clk, input real x, input logic [1:0] n);
          real held = 1.0, half; logic [1:0] next;
          always_ff @(posedge clk) held <= x;
          always_comb half = held / 2.0;
          always_comb next = n + 1;
          c: cover property (@(posedge clk) held * held == 2.0 && held > 0.0);
        endmodule)", 3, CheckStatus::Covered, [](const Trace& t, const Counterexample& cex) {
        REQUIRE(cex.failCycle == 1);
        CHECK(t.at("held", 0).str() == "1");
        CHECK(t.at("half", 0).str() == "0.5");
        CHECK(t.real("held", 1) == kSqrt2);
        CHECK(isNear(t.real("half", 1), kSqrt2 / 2.0));
        CHECK(t.bits("next", 1) == ((t.bits("n", 1) + 1) & 3));
    }, Ways::WithSpacer);
}

TEST_CASE("Vacuity witnesses show irrational numbers", "[irrational][vacuity]") {
    const TransitionSystem ts = convertInline(R"(
        module m(input logic clk, input real x, output real y);
          always_comb y = x - 1.0;
          always_comb assume (x > 0.0);
          a: assert property (@(posedge clk) x * x == 2.0 |-> x < 1.5);
        endmodule)");
    for (const bool coi : {true, false}) {
        const auto rep = VacuityChecker(ts).check({.depth = 2, .enableCoi = coi});
        REQUIRE(rep.properties.size() == 1);
        REQUIRE(rep.properties[0].triggered);
        REQUIRE(rep.properties[0].witness.has_value());
        const auto& witness = *rep.properties[0].witness;
        checkComplete(ts, witness);
        CHECK(Trace(ts, witness).real("x") == kSqrt2);
        CHECK(isNear(Trace(ts, witness).real("y"), kSqrt2 - 1.0));
    }
}

TEST_CASE("Irrational numbers in multi-clock mode", "[irrational][multiclock]") {
    const TransitionSystem ts = convertInline(R"(
        module m(input logic clk_a, input logic clk_b, input real x);
          real v = 0.0, w = 0.0, other = 0.0;
          always @(posedge clk_a) v <= x;
          always @(posedge clk_b) begin w <= v; other <= v + 1.0; end
          always_comb assume (x >= 0.0);
          always_comb a: assert (w * w != 2.0);
        endmodule)", {}, {.multiClock = true});
    for (const bool coi : {true, false}) {
        const auto rep = check(ts, {.depth = 10, .enableCoi = coi});
        REQUIRE(rep.results.at(0).status == CheckStatus::Fail);
        const auto& cex = *rep.results[0].cex;
        checkComplete(ts, cex);
        CHECK(Trace(ts, cex).real("w", cex.failCycle) == kSqrt2);
        CHECK(isNear(Trace(ts, cex).real("other", cex.failCycle), kSqrt2 + 1.0));
    }
}

TEST_CASE("Rational traces are printed as before", "[irrational][value]") {
    forEachTrace(R"(
        module m(input logic clk, input real x, input real y);
          real third, product;
          always_comb third = x / 3.0;
          always_comb product = x * y;
          a: assert property (@(posedge clk) x != 2.5 || y != 4.0);
        endmodule)", 1, CheckStatus::Fail, [](const Trace& t, const Counterexample&) {
        CHECK(t.at("x").str() == "2.5");
        CHECK(t.at("y").str() == "4");
        CHECK(t.at("third").str() == "5/6 (~0.833333)");
        CHECK(t.at("product").str() == "10");
        for (const char* name : {"x", "y", "third", "product"})
            CHECK_FALSE(t.at(name).isIrrational());
    });
}

TEST_CASE("Random polynomial signals follow irrational inputs", "[irrational][oracle]") {
    // Wires and registers with random polynomials, compared with double arithmetic.
    const char* const kRoots[] = {"2.0", "3.0", "5.0", "0.5", "7.25"};
    uint32_t seed = 12345;
    auto pick = [&](uint32_t n) { return (seed = seed * 1664525u + 1013904223u) / 65536 % n; };
    for (int run = 0; run < 25; ++run) {
        const std::string root = kRoots[pick(5)];
        const std::string sign = pick(2) ? ">" : "<";
        const int a = static_cast<int>(pick(7)) - 3, b = static_cast<int>(pick(7)) - 3,
                  c = static_cast<int>(pick(7)) - 3;
        const std::string poly = "(" + std::to_string(a) + ".0) * q * q * q + (" +
                                 std::to_string(b) + ".0) * q + (" + std::to_string(c) + ".0)";
        INFO("q = root of " << root << ", q " << sign << " 0, p = " << poly);
        forEachTrace(R"(
            module m(input logic clk, input real x);
              real q = 0.0, p, sum = 0.0; logic [2:0] cnt = 0; logic positive;
              always_ff @(posedge clk) begin q <= x; sum <= sum + p; cnt <= cnt + 1; end
              always_comb p = )" + poly + R"(;
              always_comb positive = p > 0.0;
              a: assert property (@(posedge clk) !(cnt == 2 && q * q == )" + root + " && q " +
                         sign + R"( 0.0));
            endmodule)", 3, CheckStatus::Fail, [&](const Trace& t, const Counterexample& cex) {
            REQUIRE(cex.failCycle == 2);
            CHECK(t.real("q", 2) == (sign == ">" ? 1 : -1) * std::sqrt(std::stod(root)));
            double sum = 0.0;
            for (uint32_t n = 0; n <= 2; ++n) {
                const double q = t.real("q", n), p = a * q * q * q + b * q + c;
                CHECK(isNear(t.real("p", n), p, 1e-9));
                CHECK(isNear(t.real("sum", n), sum, 1e-9));
                if (std::abs(p) > 1e-6)
                    CHECK(t.bits("positive", n) == (p > 0.0));
                sum += p;
            }
        });
    }
}

TEST_CASE("Replay uses irrational numbers of real traces", "[irrational][replay]") {
    const TransitionSystem ts = convertInline(R"(
        module m(input real x);
          always_comb assume (x > 0.0);
          always_comb a_exact: assert (x * x != 2.0);
          always_comb a_near:  assert (!(x * x == 2.0) && !(x * x > 1.99999 && x * x < 2.00001));
        endmodule)");
    for (const bool coi : {true, false}) {
        CheckReport rep = check(ts, {.depth = 1, .enableCoi = coi});
        FloatReplayer(ts, ts).annotate(rep);
        REQUIRE(rep.results.size() == 2);
        CHECK(rep.results[0].cex->floatReplay == FloatReplay::NotReproduced);
        CHECK(rep.results[1].cex->floatReplay == FloatReplay::Reproduced);
    }
}
