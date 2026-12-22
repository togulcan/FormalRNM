// SPDX-License-Identifier: MIT
// End-to-end regression suite running elaborate -> convert -> check across
// every benchmark in examples/.

#include "bmc.hpp"
#include "convert.hpp"
#include "frontend.hpp"
#include "smt_exporter.hpp"
#include "vcd.hpp"

#include <catch2/catch_test_macros.hpp>
#include <z3++.h>

#include <sstream>
#include <string>
#include <vector>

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

namespace {

std::string evalSmtWithZ3(const std::string& script) {
    z3::context ctx;
    std::string timed = "(set-option :timeout 5000)\n" + script;
    Z3_string raw = Z3_eval_smtlib2_string(ctx, timed.c_str());
    REQUIRE(raw != nullptr);
    std::string out(raw);
    INFO("Z3 output:\n" << out << "\nSMT script:\n" << script);
    CHECK(out.find("error") == std::string::npos);
    CHECK(out.find("Error") == std::string::npos);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' '))
        out.pop_back();
    while (!out.empty() && (out.front() == '\n' || out.front() == '\r' || out.front() == ' '))
        out.erase(out.begin());
    return out;
}

ir::TransitionSystem loadTs(const std::string& fullPath) {
    auto elab = elaborate({.files = {fullPath}});
    INFO("Elaboration diagnostics for " << fullPath << ":\n" << elab.diagnostics);
    REQUIRE(elab.ok());
    return convert(*elab.design);
}

} // namespace

TEST_CASE("regression: SMT-LIB2, VMT, and CHC export cross-check with Z3 and Spacer",
          "[e2e][regression][smt]") {
    // 1. Cross-check SMT-LIB2 unrolled BMC + VMT parsing across every benchmark in examples/.
    struct ExampleSpec {
        const char* file;
        uint32_t depth;
    };
    const std::vector<ExampleSpec> examples = {
        {"uvlo_monitor.sv", 10},
        {"dac_ramp_checker.sv", 15},
        {"ldo_regulator.sv", 8},
        {"window_supervisor.sv", 8},
        {"hierarchical_pmic.sv", 6},
    };

    for (const auto& ex : examples) {
        INFO("Example: " << ex.file);
        auto ts = loadTs(std::string(FORMALRNM_EXAMPLES_DIR) + "/" + ex.file);
        auto bmcReport = check(ts, {.depth = ex.depth, .engine = Engine::Bmc, .checkVacuity = false});
        REQUIRE_FALSE(bmcReport.results.empty());

        // Whole-design VMT export must parse & type-check cleanly in Z3.
        std::string vmt = exportSmt(ts, {.format = SmtFormat::Vmt});
        CHECK(vmt.find(":init true") != std::string::npos);
        CHECK(vmt.find(":trans true") != std::string::npos);
        CHECK(vmt.find(":invar-property 0") != std::string::npos);
        evalSmtWithZ3(vmt);

        // Per-property SMT-LIB2 BMC verdict from Z3 must match FormalRNM's BmcEngine exactly.
        for (const auto& r : bmcReport.results) {
            INFO("Property: " << ex.file << "::" << r.name);
            std::string smt2 = exportSmt(
                ts, {.format = SmtFormat::Smt2, .depth = ex.depth, .property = r.name});
            std::string z3Verdict = evalSmtWithZ3(smt2);
            if (r.isCover()) {
                CHECK(z3Verdict == (r.status == CheckStatus::Covered ? "sat" : "unsat"));
            } else {
                CHECK(z3Verdict == (r.status == CheckStatus::Fail ? "sat" : "unsat"));
            }
        }
    }

    // 2. Cross-check $rtoi domain-bridge benchmark (`bipolar_adc.sv`) in SMT-LIB2 and VMT.
    {
        auto ts = loadTs(std::string(FORMALRNM_REGRESSION_DESIGNS_DIR) + "/bipolar_adc.sv");
        auto rep = check(ts, {.depth = 3, .engine = Engine::Bmc, .checkVacuity = false});
        evalSmtWithZ3(exportSmt(ts, {.format = SmtFormat::Vmt}));
        for (const auto& r : rep.results) {
            INFO("bipolar_adc::" << r.name);
            std::string smt2 =
                exportSmt(ts, {.format = SmtFormat::Smt2, .depth = 3, .property = r.name});
            CHECK(evalSmtWithZ3(smt2) == (r.status == CheckStatus::Fail ? "sat" : "unsat"));
        }
    }

    // 3. Cross-check CHC-SMT2 solved directly by Z3 Spacer on real SV-RNM benchmarks.
    struct ChcCase {
        std::string path;
        const char* prop;
        const char* expectedSpacer; // "sat" = SAFE/UNREACHABLE, "unsat" = UNSAFE/COVERED
    };
    const std::vector<ChcCase> chcCases = {
        {std::string(FORMALRNM_REGRESSION_DESIGNS_DIR) + "/unreachable_loop_fsm.sv",
         "p_never_bad_state", "sat"},
        {std::string(FORMALRNM_REGRESSION_DESIGNS_DIR) + "/unreachable_loop_fsm.sv",
         "p_false_state_zero", "unsat"},
        {std::string(FORMALRNM_REGRESSION_DESIGNS_DIR) + "/slew_rate_limiter.sv", "p_within_rails",
         "sat"},
        {std::string(FORMALRNM_REGRESSION_DESIGNS_DIR) + "/slew_rate_limiter.sv",
         "p_instant_tracking", "unsat"},
        {std::string(FORMALRNM_EXAMPLES_DIR) + "/ldo_regulator.sv", "p_disabled_no_pgood", "sat"},
        {std::string(FORMALRNM_EXAMPLES_DIR) + "/ldo_regulator.sv", "p_always_pgood_when_en",
         "unsat"},
        {std::string(FORMALRNM_EXAMPLES_DIR) + "/window_supervisor.sv", "p_no_simultaneous_uv_ov",
         "sat"},
        {std::string(FORMALRNM_EXAMPLES_DIR) + "/window_supervisor.sv",
         "p_fault_implies_latch_next", "sat"},
        {std::string(FORMALRNM_EXAMPLES_DIR) + "/window_supervisor.sv", "p_no_fault_in_nominal",
         "unsat"},
        {std::string(FORMALRNM_EXAMPLES_DIR) + "/hierarchical_pmic.sv", "p_both_ok_clears_alert",
         "sat"},
        {std::string(FORMALRNM_EXAMPLES_DIR) + "/hierarchical_pmic.sv",
         "p_vcore_never_trips_above_0v8", "unsat"},
        {std::string(FORMALRNM_REGRESSION_DESIGNS_DIR) + "/prover_parallel_simplepath_stress.sv",
         "c_cnt_3", "unsat"},
        {std::string(FORMALRNM_REGRESSION_DESIGNS_DIR) + "/prover_parallel_simplepath_stress.sv",
         "c_unreach_fsm8", "sat"},
    };

    for (const auto& c : chcCases) {
        INFO("CHC Spacer: " << c.path << "::" << c.prop);
        auto ts = loadTs(c.path);
        std::string chc = exportSmt(ts, {.format = SmtFormat::Chc, .property = c.prop});
        CHECK(chc.find("(set-logic HORN)") != std::string::npos);
        CHECK(evalSmtWithZ3(chc) == c.expectedSpacer);
    }
}
