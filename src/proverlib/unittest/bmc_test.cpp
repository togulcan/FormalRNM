// SPDX-License-Identifier: MIT
// Unit tests for the Z3-backed Bounded Model Checker (QF_BV + QF_LRA).
// Builds ir::TransitionSystem directly so BMC can be TDD'd independently of lowering.

#include "bmc.hpp"
#include "ir.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace formalrnm;
using namespace formalrnm::ir;

namespace {

const PropertyResult* findResult(const BmcReport& report, const std::string& name) {
    for (const auto& r : report.results) {
        if (r.name == name)
            return &r;
    }
    return nullptr;
}

} // namespace

TEST_CASE("BMC checks combinational BitVec invariants and violations", "[bmc][bv]") {
    TransitionSystem ts;
    ts.top = "bv_comb";

    auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input, .isTopPort = true});
    auto x = ts.ref(idX);

    // x + 0 == x  -> PASS
    auto addZero = mkExpr(Op::Add, Sort::bv(4), {x, mkBV(0, 4)});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_add_identity",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {addZero, x}),
        .enable = mkTrue(),
    });

    // x != 4'd7 -> FAIL at cycle 0
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_never_seven",
        .cond = mkExpr(Op::Ne, Sort::boolean(), {x, mkBV(7, 4)}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 3});
    CHECK_FALSE(report.allPassed());

    auto* rPass = findResult(report, "p_add_identity");
    auto* rFail = findResult(report, "p_never_seven");
    REQUIRE(rPass != nullptr);
    REQUIRE(rFail != nullptr);

    CHECK(rPass->status == CheckStatus::Pass);
    CHECK_FALSE(rPass->cex.has_value());

    CHECK(rFail->status == CheckStatus::Fail);
    REQUIRE(rFail->cex.has_value());
    CHECK(rFail->cex->failCycle == 0);
    CHECK(rFail->cex->cycles.size() == 1);
}

TEST_CASE("BMC unrolls sequential BitVec counter to exact failure cycle", "[bmc][bv]") {
    TransitionSystem ts;
    ts.top = "counter";

    // cnt starts at 0, increments by 1 every cycle.
    auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});
    ts.signals[idCnt].init = mkBV(0, 4);
    ts.signals[idCnt].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});

    // Assert cnt < 4 (holds for cycles 0,1,2,3; fails at cycle 4).
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_lt_4",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idCnt), mkBV(4, 4)}),
        .enable = mkTrue(),
    });

    SECTION("depth 4 passes (cycles 0..3)") {
        auto report = check(ts, {.depth = 4});
        REQUIRE(report.results.size() == 1);
        CHECK(report.results[0].status == CheckStatus::Pass);
        CHECK(report.allPassed());
    }

    SECTION("depth 6 fails at exact cycle 4") {
        auto report = check(ts, {.depth = 6});
        REQUIRE(report.results.size() == 1);
        CHECK(report.results[0].status == CheckStatus::Fail);
        REQUIRE(report.results[0].cex.has_value());
        CHECK(report.results[0].cex->failCycle == 4);
        CHECK(report.results[0].cex->cycles.size() == 5);
    }
}

TEST_CASE("BMC respects signed vs unsigned BitVec comparisons", "[bmc][bv]") {
    TransitionSystem ts;
    ts.top = "signed_cmp";

    // 4-bit signed value 4'b1111 (-1) is < 0, whereas unsigned 4'b1111 (15) is > 0.
    auto sNegOne = mkBV(0b1111, 4, /*isSigned=*/true);
    auto sZero = mkBV(0, 4, /*isSigned=*/true);
    auto uFifteen = mkBV(0b1111, 4, /*isSigned=*/false);
    auto uZero = mkBV(0, 4, /*isSigned=*/false);

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_signed_lt",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {sNegOne, sZero}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_unsigned_gt",
        .cond = mkExpr(Op::Gt, Sort::boolean(), {uFifteen, uZero}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    CHECK(report.allPassed());
}

TEST_CASE("BMC solves linear Real arithmetic with slew-rate dynamics", "[bmc][real]") {
    TransitionSystem ts;
    ts.top = "real_slew";

    auto idStep = ts.addSignal({.name = "step", .sort = Sort::real(), .kind = SignalKind::Input, .isTopPort = true});
    auto idV = ts.addSignal({.name = "v", .sort = Sort::real(), .kind = SignalKind::State});

    // v[0] = 0.0; v[t+1] = v[t] + step[t]; assume 0.0 <= step <= 0.5
    ts.signals[idV].init = mkReal("0.0");
    ts.signals[idV].next = mkExpr(Op::Add, Sort::real(), {ts.ref(idV), ts.ref(idStep)});

    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_step_bounds",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idStep), mkReal("0.0")}),
                      mkExpr(Op::Le, Sort::boolean(), {ts.ref(idStep), mkReal("0.5")})),
        .enable = mkTrue(),
    });

    // By cycle 3 (after 3 steps of <= 0.5), v <= 1.5 always holds.
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_bounded_at_depth_4",
        .cond = mkExpr(Op::Le, Sort::boolean(), {ts.ref(idV), mkReal("1.5")}),
        .enable = mkTrue(),
    });

    // Can v stay < 1.25? Fails at cycle 3 (since 3 * 0.5 = 1.5 >= 1.25).
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_below_1v25",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idV), mkReal("1.25")}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 4});
    auto* rPass = findResult(report, "p_bounded_at_depth_4");
    auto* rFail = findResult(report, "p_below_1v25");
    REQUIRE(rPass != nullptr);
    REQUIRE(rFail != nullptr);

    CHECK(rPass->status == CheckStatus::Pass);
    CHECK(rFail->status == CheckStatus::Fail);
    REQUIRE(rFail->cex.has_value());
    CHECK(rFail->cex->failCycle == 3);
}

TEST_CASE("BMC solves mixed BitVec + Real domain bridge ($itor)", "[bmc][mixed]") {
    TransitionSystem ts;
    ts.top = "mixed_dac";

    auto idCode = ts.addSignal({.name = "code", .sort = Sort::bv(4), .kind = SignalKind::Input, .isTopPort = true});
    auto idVout = ts.addSignal({.name = "vout", .sort = Sort::real(), .kind = SignalKind::Wire, .isTopPort = true});

    // vout = $itor(code) * 0.1 + 0.05
    auto codeReal = mkExpr(Op::IntToReal, Sort::real(), {ts.ref(idCode)});
    ts.signals[idVout].def = mkExpr(
        Op::Add, Sort::real(),
        {mkExpr(Op::Mul, Sort::real(), {codeReal, mkReal("0.1")}), mkReal("0.05")});

    // Assert: (vout > 1.0) -> (code >= 10)  [PASS]
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_threshold_exact",
        .cond = mkImplies(mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idVout), mkReal("1.0")}),
                          mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idCode), mkBV(10, 4)})),
        .enable = mkTrue(),
    });

    // Assert: (vout > 1.0) -> (code >= 11)  [FAIL when code == 10, vout == 1.05]
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_threshold_off_by_one",
        .cond = mkImplies(mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idVout), mkReal("1.0")}),
                          mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idCode), mkBV(11, 4)})),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    REQUIRE(findResult(report, "p_threshold_exact") != nullptr);
    REQUIRE(findResult(report, "p_threshold_off_by_one") != nullptr);

    CHECK(findResult(report, "p_threshold_exact")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_threshold_off_by_one")->status == CheckStatus::Fail);
}

TEST_CASE("BMC honors property filter and enable conditions", "[bmc]") {
    TransitionSystem ts;
    ts.top = "filter_test";

    auto idEn = ts.addSignal({.name = "en", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input});

    // Always disabled failing assertion -> must PASS because enable == 0.
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_disabled",
        .cond = mkFalse(),
        .enable = mkFalse(),
    });
    // Failing assertion when enabled.
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_fails",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idX), mkBV(0, 4)}),
        .enable = ts.ref(idEn),
    });

    auto filtered = check(ts, {.depth = 2, .property = "p_disabled"});
    REQUIRE(filtered.results.size() == 1);
    CHECK(filtered.results[0].name == "p_disabled");
    CHECK(filtered.results[0].status == CheckStatus::Pass);
    CHECK(filtered.allPassed());
}

TEST_CASE("TraceValue represents typed BitVec and Real values", "[bmc][trace]") {
    auto b = TraceValue::bv("1010");
    CHECK(b.isBV());
    CHECK_FALSE(b.isReal());
    CHECK(b.str() == "4'b1010");
    CHECK(b.asUint64() == 10);

    auto r = TraceValue::real("121/50", 2.42);
    CHECK(r.isReal());
    CHECK_FALSE(r.isBV());
    CHECK(r.str() == "121/50");
    CHECK(r.approx == 2.42);
    CHECK_FALSE(r.asUint64().has_value());
}

TEST_CASE("formatReport formats PASS and UNKNOWN statuses consistently", "[bmc][trace]") {
    TransitionSystem ts;
    ts.top = "fmt_rep";
    BmcReport rep;
    rep.depth = 10;
    rep.results = {
        {.name = "p_ok", .location = "dut.sv:10", .status = CheckStatus::Pass},
        {.name = "p_unk", .location = "dut.sv:20", .status = CheckStatus::Unknown, .detail = "timeout"},
    };
    auto out = formatReport(ts, rep);
    CHECK(out.find("[PASS] p_ok (dut.sv:10)") != std::string::npos);
    CHECK(out.find("[UNKNOWN] p_unk (dut.sv:20) — timeout") != std::string::npos);
}

TEST_CASE("formatTrace renders cycle table and filters monitor signals", "[bmc]") {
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
}
