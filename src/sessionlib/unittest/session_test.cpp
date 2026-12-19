// SPDX-License-Identifier: MIT
// Unit tests for formalrnm::Session and TOML JobConfig loading.

#include "session.hpp"

#include <catch2/catch_test_macros.hpp>
#include <slang/ast/symbols/InstanceSymbols.h>

#include <filesystem>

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
    CHECK(s.bmcOptions().depth == 20);
    CHECK(s.bmcOptions().engine == Engine::KInduction);
    CHECK(s.bmcOptions().enableCoi == false);
    CHECK(s.bmcOptions().property == "p_reset_when_low");
    CHECK(s.bmcOptions().showMonitors == true);

    s.clearPropertySelection();
    CHECK_FALSE(s.bmcOptions().property.has_value());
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
    CHECK(s.bmcOptions().depth == 10);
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

        CHECK(job.bmc.depth == 25);
        CHECK(job.bmc.engine == Engine::KInduction);
        CHECK(job.bmc.enableCoi == false);
        CHECK(job.bmc.property == "p_safe");
        CHECK(job.bmc.showMonitors == true);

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
        CHECK(job.bmc.depth == 10);
        CHECK_FALSE(job.bmc.property.has_value());
        CHECK(job.bmc.showMonitors == false);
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
    CHECK(job.bmc.engine == Engine::KInduction);
    CHECK(job.bmc.depth == 4);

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
    CHECK_FALSE(vacJob.bmc.checkVacuity);
    CHECK(vacJob.bmc.strictVacuity);

    Session vs;
    vs.read(FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv").setTop("uvlo_monitor").setDepth(8);
    vs.setCheckVacuity(true).setStrictVacuity(false);
    CHECK_FALSE(vs.checkAssumptions().has_value());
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
    CHECK(s.checkAssumptions() == 0);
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
