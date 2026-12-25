// SPDX-License-Identifier: MIT
// Unit tests for processes with delays: the order of wake-ups, and the signals and warnings that
// the conversion generates. What the converted designs do is tested by
// tests/regression/sv_language/delays.tcl and tests/cosim/delays.py.

#include "delay_schedule.hpp"
#include "frontend_test_helpers.hpp"

#include <algorithm>

using namespace formalrnm;
using namespace formalrnm::frontend;
using namespace formalrnm::test;

namespace {

using Steps = std::vector<WakeUps::Step>;

Timeline looping(std::vector<uint64_t> delays, size_t loopStart = 0) {
    return {.delays = std::move(delays), .loopStart = loopStart, .location = {}};
}

ir::TransitionSystem convertMultiClock(const std::string& sv) {
    return convertInline(sv, {}, {.multiClock = true});
}

size_t countWarnings(const ir::TransitionSystem& ts, const std::string& text) {
    return static_cast<size_t>(std::ranges::count_if(
        ts.warnings, [&](const auto& w) { return w.find(text) != std::string::npos; }));
}

} // namespace

TEST_CASE("wake-ups of a single loop repeat at once", "[convert][delay]") {
    const auto w = computeWakeUps({looping({5})}, 10);
    REQUIRE(w);
    CHECK(w->steps == std::vector<Steps>{{{0, 0}}});
    CHECK(w->loopStart == 0);
    CHECK_FALSE(w->finishes);
}

TEST_CASE("wake-ups of several processes interleave by time", "[convert][delay]") {
    // Process 0 wakes up at 2, 4, 6, ..., process 1 at 3, 6, ...
    const auto w = computeWakeUps({looping({2}), looping({3})}, 10);
    REQUIRE(w);
    CHECK(w->steps == std::vector<Steps>{{{0, 0}}, {{1, 0}}, {{0, 0}}, {{0, 0}, {1, 0}}});
    CHECK(w->loopStart == 0);
}

TEST_CASE("wake-ups before a loop do not repeat", "[convert][delay]") {
    // Process 0 ends after 3; process 1 wakes up at 2, 7, 12, ...
    const Timeline once{.delays = {3}, .location = {}};
    const auto w = computeWakeUps({once, looping({2, 5}, 1)}, 10);
    REQUIRE(w);
    CHECK(w->steps ==
          std::vector<Steps>{{{1, 0}}, {{0, 0}}, {{1, 1}}, {{1, 1}}});
    CHECK(w->loopStart == 3);
}

TEST_CASE("wake-ups end when all processes have ended or one finishes", "[convert][delay]") {
    const Timeline once{.delays = {3}, .location = {}};
    const auto ended = computeWakeUps({once}, 10);
    REQUIRE(ended);
    CHECK(ended->steps == std::vector<Steps>{{{0, 0}}, {}});
    CHECK(ended->loopStart == 1);

    const Timeline finish{.delays = {4}, .finishes = true, .location = {}};
    const auto finished = computeWakeUps({looping({3}), finish}, 10);
    REQUIRE(finished);
    CHECK(finished->steps == std::vector<Steps>{{{0, 0}}, {{1, 0}}, {}});
    CHECK(finished->finishes);
    CHECK(finished->loopStart == 2);
}

TEST_CASE("wake-ups that do not repeat within the limit are not listed", "[convert][delay]") {
    CHECK_FALSE(computeWakeUps({looping({1000}), looping({1001})}, 100));
}

TEST_CASE("signals that model the time are hidden", "[convert][delay]") {
    const std::string sv = R"(
        module tb (input logic d);
          logic clk = 0, q, n = 0;
          always #5 clk = ~clk;
          always #7 n <= d;
          always @(posedge clk) q <= n;
          a_q: assert property (@(posedge clk) q || !q);
        endmodule
    )";
    const auto ts = convertMultiClock(sv);
    for (const auto& sig : ts.signals) {
        INFO(sig.name);
        CHECK(sig.isMonitor == sig.name.starts_with("__"));
    }
    const auto d = ts.find("d");
    REQUIRE(d);
    CHECK(ts.signals[*d].isTopPort);

    // The names must not vary: the floating-point replay finds the signals by name.
    const auto again = convertMultiClock(sv);
    REQUIRE(ts.signals.size() == again.signals.size());
    for (size_t i = 0; i < ts.signals.size(); ++i)
        CHECK(ts.signals[i].name == again.signals[i].name);
}

TEST_CASE("time advances at every tick if there are no inputs", "[convert][delay]") {
    const auto ts = convertMultiClock(R"(
        module tb;
          logic clk = 0;
          always #5 clk = ~clk;
          a_clk: assert property (@(posedge clk) !clk);
        endmodule
    )");
    CHECK(std::ranges::none_of(
        ts.signals, [](const auto& sig) { return sig.kind == ir::SignalKind::Input; }));
}

TEST_CASE("races between processes with delays are reported", "[convert][delay]") {
    const auto design = [](const std::string& reader, const std::string& writer) {
        return "module tb; logic a = 0, q = 0; wire w = a;\n" + reader + "\n" + writer +
               "\nendmodule";
    };
    const auto races = [&](const std::string& reader, const std::string& writer) {
        return countWarnings(convertMultiClock(design(reader, writer)), "race: ");
    };
    CHECK(races("always #2 q = a;", "always #2 a = ~a;") == 1);
    CHECK(races("always #2 q = w;", "always #3 a = ~a;") == 1);
    // Different times, or an assignment that takes effect later.
    CHECK(races("always #2 q = a;", "initial #3 a = 1;") == 0);
    CHECK(races("always #2 q = a;", "always #2 a <= ~a;") == 0);
}

TEST_CASE("code at time 0 reads the values from before its own assignments", "[convert][delay]") {
    const auto ts = convertInline(R"(
        module m (input logic clk, output int x, y);
          int i = 1;
          int j;
          logic [3:0] u, v;
          initial begin x = i; i = 3; y = j; j = 2; v = u; u = 1; end
          a_v: assert property (@(posedge clk) v == 0);
        endmodule
    )");
    const auto constant = [&](const std::string& name) {
        const auto& sig = ts.signals[ts.find(name).value()];
        const auto& value = sig.kind == ir::SignalKind::Wire ? sig.def : sig.init;
        REQUIRE(value);
        REQUIRE(value->op == ir::Op::ConstBV);
        return value->bits();
    };
    CHECK(constant("x") == ir::mkBV(1, 32)->bits());
    CHECK(constant("y") == ir::mkBV(0, 32)->bits());
    CHECK(constant("i") == ir::mkBV(3, 32)->bits());
    CHECK(countWarnings(ts, "'u'") == 1); // X in a simulation
}

TEST_CASE("a generated clock is the clock of a single-clock design", "[convert][delay]") {
    const auto ts = convertInline(R"(
        module tb;
          logic clk = 0;
          int n = 0;
          always #5 clk = ~clk;
          always @(negedge clk) n <= n + 1;
          a_n: assert property (@(negedge clk) n >= 0);
        endmodule
    )");
    const auto& clk = ts.signals[ts.find("clk").value()];
    CHECK(clk.kind == ir::SignalKind::Input);
    CHECK(clk.clockEdge == ir::ClockEdge::Neg);
    CHECK(ts.warnings.empty());
}
