// SPDX-License-Identifier: MIT
// Unit tests for formalrnm::Session and TOML JobConfig loading.

#include "session.hpp"

#include <catch2/catch_test_macros.hpp>
#include <slang/ast/symbols/InstanceSymbols.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

using namespace formalrnm;

TEST_CASE("Session staged read -> elaborate lifecycle and cache invalidation", "[session]") {
    Session s;
    CHECK(s.state() == Session::State::Empty);
    CHECK(s.design() == nullptr);
    CHECK(s.transitionSystem() == nullptr);
    CHECK(s.lastReport() == nullptr);

    s.read(FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv").setTop("uvlo_monitor");
    REQUIRE(s.elaborate());
    CHECK(s.state() == Session::State::Elaborated);
    REQUIRE(s.design() != nullptr);
    CHECK(s.design()->top().name == "uvlo_monitor");

    // Tweaking BMC / k-Induction options must preserve the elaborated Design!
    s.setDepth(20)
        .setEngine(Engine::KInduction)
        .setEnableCoi(false)
        .selectProperty("p_reset_when_low")
        .setShowMonitors(true);
    CHECK(s.state() == Session::State::Elaborated);
    CHECK(s.design() != nullptr);
    CHECK(s.checkOptions().depth == 20);
    CHECK(s.checkOptions().engine == Engine::KInduction);
    CHECK(s.checkOptions().enableCoi == false);
    CHECK(s.checkOptions().property == "p_reset_when_low");
    CHECK(s.checkOptions().showMonitors == true);

    s.clearPropertySelection();
    CHECK_FALSE(s.checkOptions().property.has_value());
    CHECK(s.state() == Session::State::Elaborated);

    // Modifying frontend inputs must invalidate elaboration.
    s.setParam("V_OFFSET", "0.03");
    CHECK(s.state() == Session::State::Empty);
    CHECK(s.frontendOptions().params.at("V_OFFSET") == "0.03");

    REQUIRE(s.elaborate());
    CHECK(s.state() == Session::State::Elaborated);

    s.addDefine("EXTRA_FLAG=1");
    CHECK(s.state() == Session::State::Empty);
    CHECK(s.design() == nullptr);

    // Re-elaboration succeeds cleanly.
    REQUIRE(s.elaborate());
    CHECK(s.state() == Session::State::Elaborated);

    // Full reset clears everything.
    s.reset();
    CHECK(s.state() == Session::State::Empty);
    CHECK(s.frontendOptions().files.empty());
    CHECK(s.checkOptions().depth == 10);
}

TEST_CASE("Session::elaborate reports diagnostics on failure", "[session]") {
    Session s;
    s.read("/nonexistent/missing_dut.sv");
    CHECK_FALSE(s.elaborate());
    CHECK(s.state() == Session::State::Empty);
    CHECK(s.design() == nullptr);
    CHECK_FALSE(s.lastDiagnostics().empty());
}

TEST_CASE("Session::writeVcd throws if prove() has not been called", "[session]") {
    Session s;
    CHECK_THROWS_AS(s.writeVcd("/tmp/unused.vcd"), std::logic_error);
}

TEST_CASE("parseJobToml parses full and minimal configs with path resolution", "[session][toml]") {
    SECTION("full configuration") {
        const char* toml = R"(
            [design]
            files = ["rtl/dut.sv", "/abs/pkg.sv"]
            top = "dut"
            defines = ["FOO=1", "BAR"]
            include_dirs = ["inc"]

            [design.params]
            V_OFFSET = 0.03
            WIDTH = 8

            [bmc]
            depth = 25
            engine = "kinduction"
            coi = false
            property = "p_safe"
            show_monitors = true

            [output]
            vcd = "waves/cex.vcd"
            dump_ir = true
        )";

        auto job = parseJobToml(toml, "/proj/jobs");
        REQUIRE(job.frontend.files.size() == 2);
        CHECK(job.frontend.files[0] == "/proj/jobs/rtl/dut.sv");
        CHECK(job.frontend.files[1] == "/abs/pkg.sv");
        CHECK(job.frontend.top == "dut");
        CHECK(job.frontend.defines == std::vector<std::string>{"FOO=1", "BAR"});
        REQUIRE(job.frontend.includeDirs.size() == 1);
        CHECK(job.frontend.includeDirs[0] == "/proj/jobs/inc");
        CHECK(job.frontend.params.at("V_OFFSET") == "0.03");
        CHECK(job.frontend.params.at("WIDTH") == "8");

        CHECK(job.check.depth == 25);
        CHECK(job.check.engine == Engine::KInduction);
        CHECK(job.check.enableCoi == false);
        CHECK(job.check.property == "p_safe");
        CHECK(job.check.showMonitors == true);

        CHECK(job.vcdPath == "/proj/jobs/waves/cex.vcd");
        CHECK(job.dumpIr == true);
    }

    SECTION("minimal configuration uses defaults") {
        const char* toml = R"(
            [design]
            files = ["only.sv"]
        )";
        auto job = parseJobToml(toml);
        CHECK(job.frontend.files == std::vector<std::string>{"only.sv"});
        CHECK_FALSE(job.frontend.top.has_value());
        CHECK(job.check.depth == 10);
        CHECK_FALSE(job.check.property.has_value());
        CHECK(job.check.showMonitors == false);
        CHECK_FALSE(job.vcdPath.has_value());
        CHECK(job.dumpIr == false);
    }
}

TEST_CASE("parseJobToml rejects invalid configs", "[session][toml]") {
    CHECK_THROWS_AS(parseJobToml("not valid = = toml"), std::runtime_error);
    CHECK_THROWS_AS(parseJobToml("[bmc]\ndepth = 5\n"), std::runtime_error); // missing [design]
    CHECK_THROWS_AS(parseJobToml("[design]\nfiles = []\n"), std::runtime_error);
    CHECK_THROWS_AS(parseJobToml("[design]\nfiles = [\"a.sv\"]\n[bogus]\nx = 1\n"),
                    std::runtime_error);
    CHECK_THROWS_AS(parseJobToml("[design]\nfiles = [\"a.sv\"]\nunknown_key = 1\n"),
                    std::runtime_error);
    CHECK_THROWS_AS(parseJobToml("[design]\nfiles = [\"a.sv\"]\n[bmc]\ndepth = 0\n"),
                    std::runtime_error);
    CHECK_THROWS_AS(parseJobToml("[design]\nfiles = [\"a.sv\"]\n[bmc]\ndepth = -3\n"),
                    std::runtime_error);
    CHECK_THROWS_AS(parseJobToml("[design]\nfiles = [\"a.sv\"]\n[bmc]\nengine = \"bogus\"\n"),
                    std::runtime_error);
    CHECK_THROWS_AS(parseJobToml("[design]\nfiles = [123]\n"), std::runtime_error);
}

TEST_CASE("loadJobFile loads example TOML jobs and elaborates them via Session", "[session][toml]") {
    for (const auto& [tomlFile, expectedTop] : std::vector<std::pair<std::string, std::string>>{
             {FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.toml", "uvlo_monitor"},
             {FORMALRNM_EXAMPLES_DIR "/dac_ramp_checker.toml", "dac_ramp_checker"},
         }) {
        DYNAMIC_SECTION(expectedTop) {
            auto job = loadJobFile(tomlFile);
            Session s;
            s.applyJob(job);
            REQUIRE(s.elaborate());
            CHECK(s.design()->top().name == expectedTop);
        }
    }

    CHECK_THROWS_AS(loadJobFile("/nonexistent/job.toml"), std::runtime_error);
}

TEST_CASE("Session end-to-end staged prove and re-prove without re-elaborating",
          "[session][e2e]") {
    Session s;
    s.applyJob(loadJobFile(FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.toml"));
    REQUIRE(s.elaborate());
    const Design* firstDesign = s.design();

    s.selectProperty("p_reset_when_low");
    const auto& r1 = s.prove();
    CHECK(s.state() == Session::State::Proved);
    CHECK(s.design() == firstDesign); // did not re-elaborate
    CHECK(r1.allPassed());

    // Switch property without re-elaborating or re-converting.
    s.selectProperty("p_no_glitch_reset");
    CHECK(s.state() == Session::State::Converted);
    const auto& r2 = s.prove();
    CHECK_FALSE(r2.allPassed());
    CHECK(s.design() == firstDesign);

    // Direct JobConfigLoader, FrontendDriver, and AstConverter usage.
    auto job = JobConfigLoader::parseToml(R"(
[design]
files = ["uvlo_monitor.sv"]
[bmc]
engine = "kinduction"
depth = 4
)",
                                          FORMALRNM_EXAMPLES_DIR);
    CHECK(job.check.engine == Engine::KInduction);
    CHECK(job.check.depth == 4);

    auto elabRes = FrontendDriver(job.frontend).elaborate();
    REQUIRE(elabRes.ok());
    auto converted = AstConverter(*elabRes.design).convert();
    CHECK(converted.top == "uvlo_monitor");

    // TOML vacuity flags and Session vacuity helpers.
    auto vacJob = JobConfigLoader::parseToml(R"(
[design]
files = ["uvlo_monitor.sv"]
[bmc]
depth = 8
vacuity = false
strict_vacuity = true
)",
                                             FORMALRNM_EXAMPLES_DIR);
    CHECK_FALSE(vacJob.check.checkVacuity);
    CHECK(vacJob.check.strictVacuity);

    Session vs;
    vs.read(FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv").setTop("uvlo_monitor").setDepth(8);
    vs.setCheckVacuity(true).setStrictVacuity(false);
    CHECK_FALSE(vs.checkAssumptions().conflictCycle.has_value());
    auto vacRep = vs.checkVacuity();
    CHECK(vacRep.assumptionsConsistent);

    // Invalid non-boolean vacuity TOML values must throw.
    CHECK_THROWS(JobConfigLoader::parseToml(R"(
[design]
files = ["uvlo_monitor.sv"]
[bmc]
vacuity = "yes"
)",
                                            FORMALRNM_EXAMPLES_DIR));
    CHECK_THROWS(JobConfigLoader::parseToml(R"(
[design]
files = ["uvlo_monitor.sv"]
[bmc]
strict_vacuity = 1
)",
                                            FORMALRNM_EXAMPLES_DIR));
}

TEST_CASE("Session cover witness VCD export and contradictory assume checks", "[session][e2e]") {
    Session s;
    s.read(FORMALRNM_DESIGNS_DIR "/contradictory_assumes.sv")
        .setTop("contradictory_assumes")
        .setDepth(5);
    REQUIRE(s.elaborate());
    CHECK(s.checkAssumptions().conflictCycle == 0);
    auto badVac = s.checkVacuity();
    CHECK_FALSE(badVac.assumptionsConsistent);
    CHECK(badVac.assumeConflictCycle == 0);
    CHECK_FALSE(badVac.ok());

    s.reset();
    s.read(FORMALRNM_DESIGNS_DIR "/uvlo_cover_vacuity.sv")
        .setTop("uvlo_cover_vacuity")
        .setDepth(6);
    REQUIRE(s.elaborate());
    auto vac = s.checkVacuity();
    CHECK(vac.assumptionsConsistent);
    bool sawVacuous = false;
    bool sawLive = false;
    for (const auto& p : vac.properties) {
        if (p.name == "p_vacuous_negative_vdd")
            sawVacuous = !p.triggered;
        if (p.name == "p_nonvacuous_trip")
            sawLive = p.triggered;
    }
    CHECK(sawVacuous);
    CHECK(sawLive);

    s.selectProperty("c_uvlo_trips");
    const auto& rep = s.prove();
    CHECK(rep.allPassed());
    CHECK(rep.results[0].status == CheckStatus::Covered);

    auto vcdPath = std::filesystem::temp_directory_path() / "formalrnm_session_cover_test.vcd";
    std::error_code ec;
    std::filesystem::remove(vcdPath, ec);
    CHECK(s.writeVcd(vcdPath.string(), "c_uvlo_trips"));
    CHECK(std::filesystem::exists(vcdPath));
    std::filesystem::remove(vcdPath, ec);
}

TEST_CASE("Session and TOML support explicit reset configuration without re-elaborating",
          "[session][toml][reset]") {
    auto job = JobConfigLoader::parseToml(R"(
[design]
files = ["ldo_regulator.sv"]
top = "ldo_regulator"
reset = "rst_n"
reset_active_low = true
[bmc]
engine = "kinduction"
depth = 5
property = "p_vout_bounded_high"
)",
                                          FORMALRNM_EXAMPLES_DIR);
    REQUIRE(job.convert.reset.has_value());
    CHECK(job.convert.reset->signal == "rst_n");
    CHECK(job.convert.reset->activeLow == true);

    // reset_active_low without reset must fail validation.
    CHECK_THROWS(JobConfigLoader::parseToml(R"(
[design]
files = ["ldo_regulator.sv"]
reset_active_low = false
)",
                                            FORMALRNM_EXAMPLES_DIR));

    Session s;
    s.applyJob(job);
    REQUIRE(s.elaborate());
    const Design* designPtr = s.design();
    CHECK(s.prove().allProven());

    // disableReset() preserves elaboration, invalidates conversion, and leaves vout unconstrained.
    s.disableReset();
    CHECK(s.state() == Session::State::Elaborated);
    CHECK(s.design() == designPtr);
    CHECK_FALSE(s.convertOptions().autoAsyncReset);
    CHECK_FALSE(s.prove().allPassed());

    // clearReset() restores structural async-reset auto-inference without re-elaborating.
    s.clearReset();
    CHECK(s.state() == Session::State::Elaborated);
    CHECK(s.design() == designPtr);
    CHECK(s.convertOptions().autoAsyncReset);
    CHECK(s.prove().allProven());

    // TOML `reset = "none"` disables auto-inference cleanly.
    auto noRstJob = JobConfigLoader::parseToml(R"(
[design]
files = ["ldo_regulator.sv"]
reset = "none"
)",
                                               FORMALRNM_EXAMPLES_DIR);
    CHECK_FALSE(noRstJob.convert.reset.has_value());
    CHECK_FALSE(noRstJob.convert.autoAsyncReset);
}

TEST_CASE("Unified SessionOptionRegistry and [check] TOML section handle Wave 2 options",
          "[session][toml][options]") {
    auto job = JobConfigLoader::parseToml(R"(
[design]
files = ["uvlo_monitor.sv"]
top = "uvlo_monitor"
reset = "rst_n"
max_loop_iterations = 512
max_inline_depth = 32
multiclock = true

[check]
depth = 12
engine = "kinduction"
simple_path = false
timeout_ms = 5000
rlimit = 250000
jobs = 4
)",
                                          FORMALRNM_EXAMPLES_DIR);

    CHECK(job.convert.maxLoopIterations == 512);
    CHECK(job.convert.maxInlineDepth == 32);
    CHECK(job.convert.multiClock);
    CHECK(job.check.depth == 12);
    CHECK(job.check.engine == Engine::KInduction);
    CHECK(job.check.simplePath == false);
    CHECK(job.check.timeoutMs == 5000);
    CHECK(job.check.rlimit == 250000);
    CHECK(job.check.jobs == 4);

    // Defining both [check] and [bmc] must be rejected.
    CHECK_THROWS(JobConfigLoader::parseToml(R"(
[design]
files = ["uvlo_monitor.sv"]
[check]
depth = 5
[bmc]
depth = 10
)",
                                            FORMALRNM_EXAMPLES_DIR));

    Session s;
    s.applyJob(job);
    CHECK(s.getOption("depth") == "12");
    CHECK(s.getOption("engine") == "kinduction");
    CHECK(s.getOption("simple_path") == "0");
    CHECK(s.getOption("timeout_ms") == "5000");
    CHECK(s.getOption("rlimit") == "250000");
    CHECK(s.getOption("jobs") == "4");
    CHECK(s.getOption("max_loop_iterations") == "512");
    CHECK(s.getOption("max_inline_depth") == "32");
    CHECK(s.getOption("multiclock") == "1");

    s.setOption("timeout_ms", "1000").setOption("jobs", "2").setOption("simple_path", "true");
    CHECK(s.checkOptions().timeoutMs == 1000);
    CHECK(s.checkOptions().jobs == 2);
    CHECK(s.checkOptions().simplePath == true);

    CHECK_THROWS_AS(s.setOption("nonexistent_opt", "1"), std::invalid_argument);
    CHECK_THROWS_AS(s.getOption("nonexistent_opt"), std::invalid_argument);
    CHECK(optionSpecs().size() >= 12);
}

TEST_CASE("Session exportSmt and writeSmt auto-convert and emit SMT2, VMT, and CHC",
          "[session][smt]") {
    Session s;
    s.read(FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv").setTop("uvlo_monitor").setDepth(4);

    std::string smt2 = s.exportSmt({.format = SmtFormat::Smt2, .property = "p_no_glitch_reset"});
    CHECK(s.state() == Session::State::Converted);
    CHECK(smt2.find("(check-sat)") != std::string::npos);

    std::string vmt = s.exportSmt({.format = SmtFormat::Vmt, .property = "p_no_glitch_reset"});
    CHECK(vmt.find(":init true") != std::string::npos);
    CHECK(vmt.find(":trans true") != std::string::npos);

    auto outPath = std::filesystem::temp_directory_path() / "formalrnm_session_export_test.smt2";
    std::error_code ec;
    std::filesystem::remove(outPath, ec);
    s.writeSmt(outPath.string(), {.format = SmtFormat::Chc, .property = "p_no_glitch_reset"});
    REQUIRE(std::filesystem::exists(outPath));
    {
        std::ifstream is(outPath);
        std::string text((std::istreambuf_iterator<char>(is)), std::istreambuf_iterator<char>());
        CHECK(text.find("(set-logic HORN)") != std::string::npos);
    }
    std::filesystem::remove(outPath, ec);
}

namespace {

/// Proves the design in `source` with the given options and returns the outcomes of the replays.
std::map<std::string, FloatReplay> replayOutcomes(Session& s, const std::string& source,
                                                  const std::string& name) {
    const auto path = std::filesystem::temp_directory_path() / (name + ".sv");
    std::ofstream(path) << source;
    s.read(path.string());
    const bool ok = s.elaborate();
    std::filesystem::remove(path);
    INFO(s.lastDiagnostics());
    REQUIRE(ok);
    std::map<std::string, FloatReplay> out;
    for (const auto& res : s.prove().results) {
        INFO(res.name);
        REQUIRE(res.cex.has_value());
        out[res.name] = res.cex->floatReplay;
    }
    return out;
}

} // namespace

TEST_CASE("Session replays traces with floating-point numbers", "[session][replay]") {
    // Ten steps of 0.1 give exactly 1.0, but 0.9999999999999999 in a simulator.
    const std::string source = R"(
        module accumulate(input logic clk, input logic rst_n, input real vin);
          real v; logic [4:0] n;
          always_ff @(posedge clk or negedge rst_n)
            if (!rst_n) begin v <= 0.0; n <= 0; end
            else if (n < 20) begin v <= v + 0.1; n <= n + 1; end
          default clocking @(posedge clk); endclocking
          a_exact: assert property (disable iff (!rst_n) n == 10 |-> v != 1.0);
          a_both:  assert property (disable iff (!rst_n) v < 0.55);
          c_exact: cover property (n == 10 && v == 1.0);
          c_both:  cover property (v > 0.55);
          a_div:   assert property (vin == 3.0 |-> vin / 10.0 != 0.3);
          a_mul:   assert property (vin == 3.0 |-> vin * 0.1 != 0.3);
          a_const: assert property (0.1 + 0.2 != 0.3 || vin > 5.0);
        endmodule)";
    // The simulator divides 3.0 by 10.0, which gives 0.3; the proof multiplies by exactly 1/10.
    const std::map<std::string, FloatReplay> expected = {
        {"a_exact", FloatReplay::NotReproduced}, {"a_both", FloatReplay::Reproduced},
        {"c_exact", FloatReplay::NotReproduced}, {"c_both", FloatReplay::Reproduced},
        {"a_div", FloatReplay::Reproduced},      {"a_mul", FloatReplay::NotReproduced},
        {"a_const", FloatReplay::NotReproduced},
    };

    for (const Engine engine : {Engine::Bmc, Engine::KInduction, Engine::Spacer}) {
        for (const bool coi : {true, false}) {
            INFO(toString(engine) << ", COI " << coi);
            Session s;
            s.setDepth(12).setEngine(engine).setEnableCoi(coi);
            CHECK(replayOutcomes(s, source, "formalrnm_replay") == expected);
            const auto& warnings = s.lastReport()->warnings;
            CHECK(std::ranges::count_if(warnings, [](const std::string& w) {
                      return w.find("because of rounding") != std::string::npos;
                  }) == 4);
        }
    }
}

TEST_CASE("Session replays traces with irrational numbers", "[session][replay]") {
    const std::string source = R"(
        module roots(input logic clk, input real x);
          real held = 0.0;
          always_ff @(posedge clk) held <= x;
          always_comb assume (x >= 0.0 && x <= 10.0);
          a_exact: assert property (@(posedge clk) x * x != 2.0);
          a_held:  assert property (@(posedge clk) held * held != 2.0);
          a_guard:  assert property (@(posedge clk) x * x == 2.0 |-> x < 1.4);
          c_other:  cover property (@(posedge clk) x * x * x == 3.0 || x > 9.0);
        endmodule)";
    for (const Engine engine : {Engine::Bmc, Engine::KInduction}) {
        for (const bool coi : {true, false}) {
            INFO(toString(engine) << ", COI " << coi);
            Session s;
            s.setDepth(3).setEngine(engine).setEnableCoi(coi);
            const auto outcomes = replayOutcomes(s, source, "formalrnm_replay_roots");
            // 1.4142135623730951 squared is 2.0000000000000004.
            CHECK(outcomes.at("a_exact") == FloatReplay::NotReproduced);
            CHECK(outcomes.at("a_held") == FloatReplay::NotReproduced);
            CHECK(outcomes.at("a_guard") == FloatReplay::NotReproduced);
            CHECK(outcomes.at("c_other") != FloatReplay::NotRun);
        }
    }
}

TEST_CASE("Session replays traces in multi-clock mode", "[session][replay]") {
    Session s;
    s.setMultiClock(true).setDepth(10);
    const auto outcomes = replayOutcomes(s, R"(
        module two_clocks(input logic clk_a, input logic clk_b);
          real v = 0.0, w = 0.0;
          always @(posedge clk_a) v <= v + 0.1;
          always @(posedge clk_b) w <= v;
          always_comb begin
            a_exact: assert (w != 0.3); // 0.30000000000000004
            a_both:  assert (w < 0.25);
          end
        endmodule)", "formalrnm_replay_multiclock");
    CHECK(outcomes.at("a_exact") == FloatReplay::NotReproduced);
    CHECK(outcomes.at("a_both") == FloatReplay::Reproduced);
}

TEST_CASE("Session replays nothing in a design without reals", "[session][replay]") {
    Session s;
    const auto outcomes = replayOutcomes(s, R"(
        module digital(input logic [3:0] a);
          always_comb p: assert (a != 4'd3);
        endmodule)", "formalrnm_replay_digital");
    CHECK(outcomes.at("p") == FloatReplay::NotRun);
}
