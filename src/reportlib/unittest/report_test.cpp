// SPDX-License-Identifier: MIT
// Unit tests for trace values and the text form of reports and traces.

#include "ir.hpp"
#include "report.hpp"
#include "report_formatter.hpp"
#include "trace.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace formalrnm;
using namespace formalrnm::ir;

TEST_CASE("TraceValue represents typed BitVec and Real values", "[report]") {
    auto b = TraceValue::bv("1010");
    CHECK(b.isBV());
    CHECK_FALSE(b.isReal());
    CHECK(b.str() == "4'b1010");
    CHECK(b.asUint64() == 10);

    auto r = TraceValue::real("121/50", 2.42);
    CHECK(r.isReal());
    CHECK_FALSE(r.isBV());
    CHECK(r.str() == "2.42");
    CHECK(r.rational == "121/50");
    CHECK(r.approx == 2.42);
    CHECK_FALSE(r.asUint64().has_value());
}

TEST_CASE("TraceValue prints reals as exact decimals or as a fraction", "[report]") {
    auto str = [](const char* exact, double approx) {
        return TraceValue::real(exact, approx).str();
    };
    CHECK(str("5/2", 2.5) == "2.5");
    CHECK(str("29/20", 1.45) == "1.45");
    CHECK(str("-1/20", -0.05) == "-0.05");
    CHECK(str("-7/4", -1.75) == "-1.75");
    CHECK(str("1001/10", 100.1) == "100.1");
    CHECK(str("1/1000000000000", 1e-12) == "0.000000000001"); // 12 decimals
    CHECK(str("123456789012345678901234567890/4", 3.08641972530864e28) ==
          "30864197253086419725308641972.5");
    // Integers and text that is already decimal stay as they are.
    CHECK(str("0", 0.0) == "0");
    CHECK(str("-3", -3.0) == "-3");
    CHECK(str("2.50", 2.5) == "2.50");
    // Never rounded silently.
    CHECK(str("1/3", 1.0 / 3) == "1/3 (~0.333333)");
    CHECK(str("-22/7", -22.0 / 7) == "-22/7 (~-3.14286)");
    CHECK(str("1/8192", 1.0 / 8192) == "1/8192 (~0.00012207)"); // 13 decimals
    CHECK(str("1/18446744073709551616", 0x1p-64) == "1/18446744073709551616 (~5.42101e-20)");
}

TEST_CASE("TraceValue marks irrational numbers", "[report]") {
    const std::string root = "(root-obj (+ (^ x 2) (- 2)) 2)";
    const auto v = TraceValue::real(root, 1.4142135623730951);
    CHECK(v.isIrrational());
    CHECK(v.isReal());
    CHECK_FALSE(v.isUnknown());
    CHECK(v.rational == root); // the exact value stays available
    CHECK(v.str() == "~1.41421 (irrational)");
    CHECK(TraceValue::real("(root-obj (+ (^ x 2) (- 2)) 1)", -1.4142135623730951).str() ==
          "~-1.41421 (irrational)");
    CHECK(TraceValue::real("(root-obj (+ (* 4 (^ x 2)) (- 1/7)) 2)", 1.25e-30).str() ==
          "~1.25e-30 (irrational)");

    for (const char* rational : {"0", "3", "-3", "2.5", "1/3", "-22/7"})
        CHECK_FALSE(TraceValue::real(rational, 1.0).isIrrational());
    CHECK_FALSE(TraceValue::unknownReal().isIrrational());
    CHECK(TraceValue::unknownReal().str() == "?");
    CHECK_FALSE(TraceValue::bv("101").isIrrational());
    CHECK_FALSE(TraceValue::unknownBV(3).isIrrational());
}

TEST_CASE("formatReport formats PASS and UNKNOWN statuses consistently", "[report]") {
    TransitionSystem ts;
    ts.top = "fmt_rep";
    CheckReport rep;
    rep.depth = 10;
    rep.results = {
        {.name = "p_ok", .location = "dut.sv:10", .status = CheckStatus::Pass},
        {.name = "p_unk", .location = "dut.sv:20", .status = CheckStatus::Unknown, .detail = "timeout"},
    };
    auto out = formatReport(ts, rep);
    CHECK(out.find("[PASS] p_ok (dut.sv:10)") != std::string::npos);
    CHECK(out.find("[UNKNOWN] p_unk (dut.sv:20) — timeout") != std::string::npos);
}

TEST_CASE("formatTrace renders cycle table and filters monitor signals", "[report]") {
    TransitionSystem ts;
    ts.top = "trace_fmt";
    ts.addSignal({.name = "vdd", .sort = Sort::real(), .kind = SignalKind::Input, .isTopPort = true});
    ts.addSignal({.name = "rst_n", .sort = Sort::boolean(), .kind = SignalKind::Input, .isTopPort = true});
    ts.addSignal({.name = "__mon_0", .sort = Sort::boolean(), .kind = SignalKind::State, .isMonitor = true});

    Counterexample cex;
    cex.failCycle = 1;
    cex.cycles = {
        {.cycle = 0, .values = {TraceValue::real("2.42", 2.42), TraceValue::bv("1"), TraceValue::bv("0")}},
        {.cycle = 1, .values = {TraceValue::real("2.42", 2.42), TraceValue::bv("1"), TraceValue::bv("1")}},
    };

    auto hidden = formatTrace(ts, cex, /*includeMonitors=*/false);
    CHECK(hidden.find("vdd") != std::string::npos);
    CHECK(hidden.find("2.42") != std::string::npos);
    CHECK(hidden.find("__mon_0") == std::string::npos);

    auto shown = formatTrace(ts, cex, /*includeMonitors=*/true);
    CHECK(shown.find("__mon_0") != std::string::npos);

    // Direct ReportFormatter usage matches free-function wrappers.
    ReportFormatter fmt(ts, /*includeMonitors=*/false);
    CHECK(fmt.formatTrace(cex) == hidden);
    CHECK(ReportFormatter(ts, /*includeMonitors=*/true).formatTrace(cex) == shown);

    // Reports contain the table only on request.
    CheckReport rep;
    rep.results = {{.name = "p", .location = "a.sv:1", .status = CheckStatus::Fail, .cex = cex},
                   {.name = "c", .location = "a.sv:2", .status = CheckStatus::Covered, .cex = cex}};
    const std::string fail = "[FAIL] p (a.sv:1) at cycle 1\n";
    const std::string covered = "[COVERED] c (a.sv:2) at cycle 1\n";
    CHECK(formatReport(ts, rep) == fail + covered);
    CHECK(formatReport(ts, rep, {.includeMonitors = true}) == fail + covered);
    CHECK(formatReport(ts, rep, {.showTrace = true}) ==
          fail + hidden + '\n' + covered + hidden + '\n');
    CHECK(formatReport(ts, rep, {.showTrace = true, .includeMonitors = true}) ==
          fail + shown + '\n' + covered + shown + '\n');
}

TEST_CASE("formatTrace omits the global clock and counts ticks in multi-clock mode", "[report]") {
    TransitionSystem ts;
    ts.top = "clk_fmt";
    ts.addSignal({.name = "clk", .sort = Sort::boolean(), .clockEdge = ClockEdge::Pos});
    ts.addSignal({.name = "v", .sort = Sort::real()});
    Counterexample cex;
    cex.cycles = {{.cycle = 0, .values = {TraceValue::bv("0"), TraceValue::real("5/2", 2.5)}}};

    CHECK(formatTrace(ts, cex) == "cycle | v  \n------+----\n0     | 2.5\n");

    ts.signals[0].clockEdge = ClockEdge::None;
    ts.eventDriven = true;
    CHECK(formatTrace(ts, cex) == "tick | clk  | v  \n-----+------+----\n0    | 1'b0 | 2.5\n");
}
