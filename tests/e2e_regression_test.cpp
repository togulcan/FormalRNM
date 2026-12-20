// SPDX-License-Identifier: MIT
// End-to-end regression suite running elaborate -> convert -> check across
// every benchmark in examples/.

#include "bmc.hpp"
#include "frontend.hpp"
#include "convert.hpp"
#include "vcd.hpp"

#include <catch2/catch_test_macros.hpp>

#include <sstream>

using namespace formalrnm;

namespace {

const PropertyResult* findResult(const CheckReport& report, const std::string& name) {
    for (const auto& r : report.results) {
        if (r.name == name)
            return &r;
    }
    return nullptr;
}

CheckReport runExample(const std::string& filename, CheckOptions opts = {.depth = 10},
                       ConvertOptions convOpts = {}) {
    auto elab = elaborate({.files = {std::string(FORMALRNM_EXAMPLES_DIR) + "/" + filename}});
    INFO("Elaboration diagnostics for " << filename << ":\n" << elab.diagnostics);
    REQUIRE(elab.ok());
    auto ts = convert(*elab.design, convOpts);
    return check(ts, opts);
}

} // namespace

TEST_CASE("regression: uvlo_monitor.sv", "[e2e][regression][uvlo]") {
    auto report = runExample("uvlo_monitor.sv", {.depth = 10});

    auto* pPass = findResult(report, "p_reset_when_low");
    auto* pHyst = findResult(report, "p_hysteresis_holds");
    auto* pFail = findResult(report, "p_no_glitch_reset");
    REQUIRE(pPass != nullptr);
    REQUIRE(pHyst != nullptr);
    REQUIRE(pFail != nullptr);

    CHECK(pPass->status == CheckStatus::Pass);
    CHECK_FALSE(pPass->cex.has_value());

    CHECK(pHyst->status == CheckStatus::Pass);
    CHECK_FALSE(pHyst->cex.has_value());

    CHECK(pFail->status == CheckStatus::Fail);
    REQUIRE(pFail->cex.has_value());
    // Must slew down from 3.3 V and pass through the 2-cycle deglitcher (not cycle 0).
    CHECK(pFail->cex->failCycle >= 4);
    CHECK_FALSE(pFail->cex->cycles.empty());
}

TEST_CASE("regression: uvlo_monitor.sv property filter and VCD export", "[e2e][regression][uvlo]") {
    auto elab = elaborate({.files = {FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv"}});
    REQUIRE(elab.ok());
    auto ts = convert(*elab.design, {.reset = ResetConfig{"rst_n", true}});

    auto passOnly = check(ts, {.depth = 10, .property = "p_reset_when_low"});
    REQUIRE(passOnly.results.size() == 1);
    CHECK(passOnly.allPassed());

    auto failOnly = check(ts, {.depth = 10, .property = "p_no_glitch_reset"});
    REQUIRE(failOnly.results.size() == 1);
    REQUIRE(failOnly.results[0].status == CheckStatus::Fail);
    REQUIRE(failOnly.results[0].cex.has_value());

    std::ostringstream vcd;
    writeVcd(vcd, ts, *failOnly.results[0].cex);
    CHECK(vcd.str().find("$scope module uvlo_monitor $end") != std::string::npos);
    CHECK(vcd.str().find("vdd $end") != std::string::npos);
}

TEST_CASE("regression: dac_ramp_checker.sv", "[e2e][regression][dac]") {
    // Needs depth >= 13 for the 4-bit counter to ramp from 0 to 12.
    auto report = runExample("dac_ramp_checker.sv", {.depth = 15});

    auto* pRange = findResult(report, "p_vout_in_range");
    auto* pOver1v = findResult(report, "p_over_1v_implies_code_ge_10");
    auto* pFail = findResult(report, "p_never_exceeds_1v2");
    REQUIRE(pRange != nullptr);
    REQUIRE(pOver1v != nullptr);
    REQUIRE(pFail != nullptr);

    CHECK(pRange->status == CheckStatus::Pass);
    CHECK(pOver1v->status == CheckStatus::Pass);
    CHECK(pFail->status == CheckStatus::Fail);
    REQUIRE(pFail->cex.has_value());
}

TEST_CASE("regression: ldo_regulator.sv", "[e2e][regression][ldo]") {
    auto report = runExample("ldo_regulator.sv", {.depth = 8});

    auto* pBound = findResult(report, "p_vout_bounded_high");
    auto* pDis = findResult(report, "p_disabled_no_pgood");
    auto* pFail = findResult(report, "p_always_pgood_when_en");
    REQUIRE(pBound != nullptr);
    REQUIRE(pDis != nullptr);
    REQUIRE(pFail != nullptr);

    CHECK(pBound->status == CheckStatus::Pass);
    CHECK(pDis->status == CheckStatus::Pass);
    CHECK(pFail->status == CheckStatus::Fail);
    REQUIRE(pFail->cex.has_value());
}

TEST_CASE("regression: window_supervisor.sv", "[e2e][regression][supervisor]") {
    auto report = runExample("window_supervisor.sv", {.depth = 8});

    auto* pDisjoint = findResult(report, "p_no_simultaneous_uv_ov");
    auto* pLatch = findResult(report, "p_fault_implies_latch_next");
    auto* pFail = findResult(report, "p_no_fault_in_nominal");
    REQUIRE(pDisjoint != nullptr);
    REQUIRE(pLatch != nullptr);
    REQUIRE(pFail != nullptr);

    CHECK(pDisjoint->status == CheckStatus::Pass);
    CHECK(pLatch->status == CheckStatus::Pass);
    CHECK(pFail->status == CheckStatus::Fail);
    REQUIRE(pFail->cex.has_value());
}

TEST_CASE("regression: hierarchical_pmic.sv", "[e2e][regression][hierarchy]") {
    auto report = runExample("hierarchical_pmic.sv", {.depth = 6});

    auto* pPass = findResult(report, "p_both_ok_clears_alert");
    auto* pFail = findResult(report, "p_vcore_never_trips_above_0v8");
    REQUIRE(pPass != nullptr);
    REQUIRE(pFail != nullptr);

    CHECK(pPass->status == CheckStatus::Pass);
    CHECK(pFail->status == CheckStatus::Fail);
    REQUIRE(pFail->cex.has_value());
}
