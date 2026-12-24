// SPDX-License-Identifier: MIT
// Unit tests for the FormalRNM CLI parser and command runner.

#include "cli.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

using namespace formalrnm;

namespace {

CliCommand parse(std::vector<const char*> args) {
    return parseCliArgs(static_cast<int>(args.size()), args.data());
}

struct CliRunOutput {
    int code = -1;
    std::string out;
    std::string err;
};

CliRunOutput invoke(std::vector<const char*> args) {
    std::ostringstream out, err;
    int code = runCli(static_cast<int>(args.size()), args.data(), out, err);
    return {code, out.str(), err.str()};
}

} // namespace

TEST_CASE("parseCliArgs handles help and version", "[cli]") {
    CHECK(parse({"formalrnm"}).kind == CliCommand::Kind::Help);
    CHECK(parse({"formalrnm", "--help"}).kind == CliCommand::Kind::Help);
    CHECK(parse({"formalrnm", "-h"}).kind == CliCommand::Kind::Help);
    CHECK(parse({"formalrnm", "--version"}).kind == CliCommand::Kind::Version);
    CHECK(parse({"formalrnm", "-V"}).kind == CliCommand::Kind::Version);
}

TEST_CASE("parseCliArgs parses check command with all options", "[cli]") {
    auto cmd = parse({
        "formalrnm", "check", "a.sv", "b.sv",
        "--top", "my_top",
        "--depth", "12",
        "--engine", "kinduction",
        "--no-coi",
        "--property", "p_ok",
        "-DFOO=1", "-D", "BAR",
        "-Iinc1", "-I", "inc2",
        "-GV_OFFSET=0.03", "--param", "WIDTH=8",
        "--vcd", "out.vcd",
        "--dump-ir",
        "--show-monitors",
    });

    CHECK(cmd.kind == CliCommand::Kind::Check);
    CHECK(cmd.job.frontend.files == std::vector<std::string>{"a.sv", "b.sv"});
    CHECK(cmd.job.frontend.top == "my_top");
    CHECK(cmd.job.frontend.defines == std::vector<std::string>{"FOO=1", "BAR"});
    CHECK(cmd.job.frontend.includeDirs == std::vector<std::string>{"inc1", "inc2"});
    CHECK(cmd.job.frontend.params.at("V_OFFSET") == "0.03");
    CHECK(cmd.job.frontend.params.at("WIDTH") == "8");
    CHECK(cmd.job.check.depth == 12);
    CHECK(cmd.job.check.engine == Engine::KInduction);
    CHECK(cmd.job.check.enableCoi == false);
    CHECK(cmd.job.check.property == "p_ok");
    CHECK(cmd.job.check.showMonitors == true);
    CHECK(cmd.job.vcdPath == "out.vcd");
    CHECK(cmd.job.dumpIr == true);
}

TEST_CASE("parseCliArgs parses run command with overrides", "[cli]") {
    auto cmd = parse({
        "formalrnm", "run", "examples/uvlo_monitor.toml",
        "-k", "20", "--kinduction", "--no-coi", "-p", "p_reset_when_low", "--vcd", "cex.vcd",
        "--dump-ir",
    });

    CHECK(cmd.kind == CliCommand::Kind::RunJob);
    CHECK(cmd.jobFile == "examples/uvlo_monitor.toml");
    JobConfig job;
    cmd.applyOverrides(job);
    CHECK(job.check.depth == 20);
    CHECK(job.check.engine == Engine::KInduction);
    CHECK(job.check.enableCoi == false);
    CHECK(job.check.property == "p_reset_when_low");
    CHECK(job.vcdPath == "cex.vcd");
    CHECK(job.dumpIr == true);
}

TEST_CASE("parseCliArgs parses elaborate command", "[cli]") {
    auto cmd = parse({"formalrnm", "elaborate", "dut.sv", "--top", "dut", "-DX=1"});
    CHECK(cmd.kind == CliCommand::Kind::Elaborate);
    CHECK(cmd.job.frontend.files == std::vector<std::string>{"dut.sv"});
    CHECK(cmd.job.frontend.top == "dut");
    CHECK(cmd.job.frontend.defines == std::vector<std::string>{"X=1"});
}

TEST_CASE("parseCliArgs parses Tcl script and interactive shell invocations", "[cli]") {
    auto direct = parse({"formalrnm", "examples/uvlo_monitor.tcl"});
    CHECK(direct.kind == CliCommand::Kind::RunTcl);
    CHECK(direct.tclFile == "examples/uvlo_monitor.tcl");

    auto dashF = parse({"formalrnm", "-f", "flow.tcl"});
    CHECK(dashF.kind == CliCommand::Kind::RunTcl);
    CHECK(dashF.tclFile == "flow.tcl");

    auto subTcl = parse({"formalrnm", "tcl", "flow.tcl"});
    CHECK(subTcl.kind == CliCommand::Kind::RunTcl);
    CHECK(subTcl.tclFile == "flow.tcl");

    auto runTcl = parse({"formalrnm", "run", "flow.tcl"});
    CHECK(runTcl.kind == CliCommand::Kind::RunTcl);
    CHECK(runTcl.tclFile == "flow.tcl");

    CHECK(parse({"formalrnm", "shell"}).kind == CliCommand::Kind::TclShell);
    CHECK(parse({"formalrnm", "-i"}).kind == CliCommand::Kind::TclShell);

    CHECK_THROWS_AS(parse({"formalrnm", "-f"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "tcl", "a.tcl", "b.tcl"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "run", "flow.tcl", "--depth", "5"}), std::runtime_error);
}

TEST_CASE("parseCliArgs rejects invalid invocations", "[cli]") {
    CHECK_THROWS_AS(parse({"formalrnm", "bogus"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "check"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "run"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "run", "a.toml", "b.toml"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "check", "a.sv", "--depth", "0"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "check", "a.sv", "--depth", "abc"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "check", "a.sv", "--depth"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "check", "a.sv", "--unknown-flag"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "check", "a.sv", "--engine", "bogus"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "elaborate", "a.sv", "--depth", "5"}), std::runtime_error);
    CHECK_THROWS_AS(parse({"formalrnm", "elaborate", "a.sv", "--kinduction"}), std::runtime_error);
}

TEST_CASE("runCli executes help, version, and elaborate commands", "[cli]") {
    SECTION("--help returns 0") {
        auto r = invoke({"formalrnm", "--help"});
        CHECK(r.code == 0);
        CHECK(r.out.find("Usage:") != std::string::npos);
        CHECK(r.err.empty());
    }

    SECTION("--version returns 0") {
        auto r = invoke({"formalrnm", "--version"});
        CHECK(r.code == 0);
        CHECK(r.out.find("formalrnm ") != std::string::npos);
    }

    SECTION("elaborate succeeds on valid SV-RNM example") {
        auto r = invoke({"formalrnm", "elaborate", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv"});
        CHECK(r.code == 0);
        CHECK(r.out.find("uvlo_monitor") != std::string::npos);
    }

    SECTION("elaborate returns exit code 2 on missing file") {
        auto r = invoke({"formalrnm", "elaborate", "/nonexistent/file.sv"});
        CHECK(r.code == 2);
        CHECK_FALSE(r.err.empty());
    }

    SECTION("invalid CLI usage returns exit code 2") {
        auto r = invoke({"formalrnm", "unknown_cmd"});
        CHECK(r.code == 2);
        CHECK(r.err.find("error:") != std::string::npos);
    }

    SECTION("direct .tcl script runs read + elaborate and exits 0") {
        auto tclPath = std::filesystem::temp_directory_path() / "formalrnm_cli_elab.tcl";
        {
            std::ofstream os(tclPath);
            os << "read {" << FORMALRNM_EXAMPLES_DIR << "/uvlo_monitor.sv}\n"
               << "elaborate -top uvlo_monitor\n"
               << "set_depth 15\n";
        }
        auto r = invoke({"formalrnm", tclPath.c_str()});
        std::error_code ec;
        std::filesystem::remove(tclPath, ec);
        INFO("stderr:\n" << r.err);
        CHECK(r.code == 0);
        CHECK(r.out.find("Elaborated top module: uvlo_monitor") != std::string::npos);
    }

    SECTION("missing .tcl script returns exit code 2") {
        auto r = invoke({"formalrnm", "-f", "/nonexistent/missing.tcl"});
        CHECK(r.code == 2);
        CHECK(r.err.find("error:") != std::string::npos);
    }
}

TEST_CASE("runCli check/run end-to-end exit codes on uvlo_monitor", "[cli][e2e]") {
    SECTION("passing property exits 0") {
        auto r = invoke({"formalrnm", "run", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.toml",
                         "--property", "p_reset_when_low"});
        INFO("stdout:\n" << r.out << "\nstderr:\n" << r.err);
        CHECK(r.code == 0);
        CHECK(r.out.find("[PASS] p_reset_when_low") != std::string::npos);
    }

    SECTION("kinduction proves unbounded property and exits 0") {
        auto r = invoke({"formalrnm", "check", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                         "--kinduction", "--depth", "5", "--property", "p_reset_when_low"});
        INFO("stdout:\n" << r.out << "\nstderr:\n" << r.err);
        CHECK(r.code == 0);
        CHECK(r.out.find("[PROVEN] p_reset_when_low") != std::string::npos);
    }

    SECTION("failing property exits 1 and prints trace") {
        auto r = invoke({"formalrnm", "check", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv", "--depth",
                         "10", "--property", "p_no_glitch_reset"});
        INFO("stdout:\n" << r.out << "\nstderr:\n" << r.err);
        CHECK(r.code == 1);
        CHECK(r.out.find("[FAIL] p_no_glitch_reset") != std::string::npos);
    }

    SECTION("CliParser and CliRunner direct OOP invocation") {
        std::vector<const char*> args{"formalrnm", "check", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                                      "--kinduction", "--depth", "5", "--property",
                                      "p_reset_when_low"};
        auto cmd = CliParser().parse(static_cast<int>(args.size()), args.data());
        CHECK(cmd.kind == CliCommand::Kind::Check);
        CHECK(cmd.job.check.engine == Engine::KInduction);

        std::ostringstream out, err;
        int rc = CliRunner(out, err).execute(cmd);
        CHECK(rc == 0);
        CHECK(out.str().find("[PROVEN] p_reset_when_low") != std::string::npos);
    }

    SECTION("CLI --no-vacuity and --strict-vacuity flags and elaborate rejection") {
        std::vector<const char*> args{"formalrnm", "check", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                                      "--no-vacuity", "--strict-vacuity"};
        auto cmd = CliParser().parse(static_cast<int>(args.size()), args.data());
        CHECK_FALSE(cmd.job.check.checkVacuity);
        CHECK(cmd.job.check.strictVacuity);

        std::vector<const char*> bad1{"formalrnm", "elaborate",
                                      FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv", "--no-vacuity"};
        CHECK_THROWS_AS(CliParser().parse(static_cast<int>(bad1.size()), bad1.data()),
                        std::runtime_error);
        std::vector<const char*> bad2{"formalrnm", "elaborate",
                                      FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                                      "--strict-vacuity"};
        CHECK_THROWS_AS(CliParser().parse(static_cast<int>(bad2.size()), bad2.data()),
                        std::runtime_error);

        std::vector<const char*> runToml{"formalrnm", "run",
                                         FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.toml",
                                         "--no-vacuity", "--strict-vacuity"};
        auto runCmd = CliParser().parse(static_cast<int>(runToml.size()), runToml.data());
        JobConfig job;
        runCmd.applyOverrides(job);
        CHECK(job.check.checkVacuity == false);
        CHECK(job.check.strictVacuity == true);

        std::vector<const char*> badRunTcl{"formalrnm", "run", "script.tcl", "--strict-vacuity"};
        CHECK_THROWS_AS(CliParser().parse(static_cast<int>(badRunTcl.size()), badRunTcl.data()),
                        std::runtime_error);
    }

    SECTION("CLI --reset / --reset-active-low / --reset-active-high parsing") {
        std::vector<const char*> activeLow{"formalrnm", "check",
                                           FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv", "--reset",
                                           "rst_n"};
        auto cLow = CliParser().parse(static_cast<int>(activeLow.size()), activeLow.data());
        REQUIRE(cLow.job.convert.reset.has_value());
        CHECK(cLow.job.convert.reset->signal == "rst_n");
        CHECK(cLow.job.convert.reset->activeLow == true);

        std::vector<const char*> activeHigh{"formalrnm", "check",
                                            FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv", "--reset",
                                            "rst", "--reset-active-high"};
        auto cHigh = CliParser().parse(static_cast<int>(activeHigh.size()), activeHigh.data());
        REQUIRE(cHigh.job.convert.reset.has_value());
        CHECK(cHigh.job.convert.reset->signal == "rst");
        CHECK(cHigh.job.convert.reset->activeLow == false);

        // Polarity flag without --reset must be rejected.
        std::vector<const char*> noRst{"formalrnm", "check",
                                       FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                                       "--reset-active-high"};
        CHECK_THROWS_AS(CliParser().parse(static_cast<int>(noRst.size()), noRst.data()),
                        std::runtime_error);

        // --no-reset disables auto async-reset inference and conflicts with --reset.
        std::vector<const char*> disRst{"formalrnm", "check",
                                        FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv", "--no-reset"};
        auto cDis = CliParser().parse(static_cast<int>(disRst.size()), disRst.data());
        CHECK_FALSE(cDis.job.convert.autoAsyncReset);
        CHECK_FALSE(cDis.job.convert.reset.has_value());

        std::vector<const char*> both{"formalrnm", "check",
                                      FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv", "--reset", "rst_n",
                                      "--no-reset"};
        CHECK_THROWS_AS(CliParser().parse(static_cast<int>(both.size()), both.data()),
                        std::runtime_error);
    }

    SECTION("CLI e2e cover witnesses, vacuity warning, and strict vacuity exit codes") {
        auto rCov = invoke({"formalrnm", "check", FORMALRNM_DESIGNS_DIR "/uvlo_cover_vacuity.sv",
                            "--depth", "6", "--property", "c_uvlo_trips"});
        CHECK(rCov.code == 0);
        CHECK(rCov.out.find("[COVERED] c_uvlo_trips") != std::string::npos);

        // With --no-reset, deglitch_cnt starts unconstrained so 3 is reachable at cycle 0.
        auto rNoReset = invoke({"formalrnm", "check",
                                FORMALRNM_DESIGNS_DIR "/uvlo_cover_vacuity.sv", "--no-reset",
                                "--depth", "6", "--property", "c_cnt_reaches_3"});
        CHECK(rNoReset.code == 0);
        CHECK(rNoReset.out.find("[COVERED] c_cnt_reaches_3") != std::string::npos);

        // By default, structural async reset initializes deglitch_cnt to 0 and saturates at 2.
        auto rUnreach = invoke({"formalrnm", "check",
                                FORMALRNM_DESIGNS_DIR "/uvlo_cover_vacuity.sv", "--depth", "6",
                                "--property", "c_cnt_reaches_3"});
        CHECK(rUnreach.code == 1);
        CHECK(rUnreach.out.find("[UNREACHABLE] c_cnt_reaches_3") != std::string::npos);

        auto rWarn = invoke({"formalrnm", "check",
                             FORMALRNM_DESIGNS_DIR "/uvlo_cover_vacuity.sv", "--depth", "6",
                             "--property", "p_vacuous_negative_vdd"});
        CHECK(rWarn.code == 0);
        CHECK(rWarn.out.find("[VACUOUS]") != std::string::npos);

        auto rStrict = invoke({"formalrnm", "check",
                               FORMALRNM_DESIGNS_DIR "/uvlo_cover_vacuity.sv", "--depth", "6",
                               "--property", "p_vacuous_negative_vdd", "--strict-vacuity"});
        CHECK(rStrict.code == 1);

        auto rOff = invoke({"formalrnm", "check",
                            FORMALRNM_DESIGNS_DIR "/uvlo_cover_vacuity.sv", "--depth", "6",
                            "--property", "p_vacuous_negative_vdd", "--no-vacuity",
                            "--strict-vacuity"});
        CHECK(rOff.code == 0);

        auto rAssume = invoke({"formalrnm", "check",
                               FORMALRNM_DESIGNS_DIR "/contradictory_assumes.sv", "--depth", "5",
                               "--strict-vacuity"});
        CHECK(rAssume.code == 1);
        CHECK(rAssume.out.find("[WARN] assumptions become unsatisfiable at cycle 0") !=
              std::string::npos);

        // Contradictory assumptions make every assertion hold, which is no success either way.
        auto rAssumeLax = invoke({"formalrnm", "check",
                                  FORMALRNM_DESIGNS_DIR "/contradictory_assumes.sv", "--depth",
                                  "5"});
        CHECK(rAssumeLax.code == 1);
    }

    SECTION("a design without properties is not a success") {
        auto r = invoke({"formalrnm", "check", FORMALRNM_DESIGNS_DIR "/no_properties.sv"});
        INFO("stdout:\n" << r.out << "\nstderr:\n" << r.err);
        CHECK(r.code == 1);
        CHECK(r.out.find("no assert or cover properties") != std::string::npos);
    }

    SECTION("CLI Wave 2 solver limits, jobs, simple-path, and conversion caps") {
        std::vector<const char*> args{
            "formalrnm", "check", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
            "--timeout", "3000", "--rlimit", "50000", "--jobs", "4", "--no-simple-path",
            "--max-loop-iterations", "512", "--max-inline-depth", "24", "--multiclock"};
        auto cmd = CliParser().parse(static_cast<int>(args.size()), args.data());
        CHECK(cmd.job.check.timeoutMs == 3000);
        CHECK(cmd.job.check.rlimit == 50000);
        CHECK(cmd.job.check.jobs == 4);
        CHECK(cmd.job.check.simplePath == false);
        CHECK(cmd.job.convert.maxLoopIterations == 512);
        CHECK(cmd.job.convert.maxInlineDepth == 24);
        CHECK(cmd.job.convert.multiClock);

        // Elaborate rejects prover/conversion-limit flags.
        std::vector<const char*> badElab{"formalrnm", "elaborate",
                                         FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv", "--timeout",
                                         "1000"};
        CHECK_THROWS_AS(CliParser().parse(static_cast<int>(badElab.size()), badElab.data()),
                        std::runtime_error);

        // End-to-end --rlimit 1 returns exit code 1 with [UNKNOWN].
        auto rUnk = invoke({"formalrnm", "check", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                            "--reset", "rst_n", "--depth", "6", "--rlimit", "1", "--property",
                            "p_no_glitch_reset"});
        CHECK(rUnk.code == 1);
        CHECK(rUnk.out.find("[UNKNOWN] p_no_glitch_reset") != std::string::npos);

        // End-to-end `run` with TOML `[check]` + CLI overrides (--no-reset, --reset, --jobs,
        // --no-simple-path, --dump-ir, --vcd) on reset_corner_cases_stress.sv.
        auto tmpDir = std::filesystem::temp_directory_path() / "formalrnm_cli_stress";
        std::filesystem::create_directories(tmpDir);
        auto tomlPath = tmpDir / "reset_stress_job.toml";
        auto vcdPath = tmpDir / "reset_stress_out.vcd";
        {
            std::ofstream os(tomlPath);
            REQUIRE(os.good());
            os << "[design]\n"
               << "files = [\"" << FORMALRNM_DESIGNS_DIR << "/reset_corner_cases_stress.sv\"]\n"
               << "top = \"reset_corner_cases_stress\"\n"
               << "[check]\n"
               << "depth = 6\n"
               << "engine = \"kinduction\"\n"
               << "property = \"p_hier_cnt_bound\"\n"
               << "jobs = 2\n";
        }

        // Default TOML proves p_hier_cnt_bound unboundedly -> exit 0.
        const std::string tomlStr = tomlPath.string();
        const std::string vcdStr = vcdPath.string();
        auto rTomlOk = invoke({"formalrnm", "run", tomlStr.c_str(), "--jobs", "4", "--dump-ir"});
        INFO("stdout:\n" << rTomlOk.out << "\nstderr:\n" << rTomlOk.err);
        CHECK(rTomlOk.code == 0);
        CHECK(rTomlOk.out.find("transition system 'reset_corner_cases_stress'") !=
              std::string::npos);
        CHECK(rTomlOk.out.find("[PROVEN] p_hier_cnt_bound") != std::string::npos);

        // Overriding with --no-reset disables async reset -> p_hier_cnt_bound FAILS + writes VCD!
        std::error_code ec;
        std::filesystem::remove(vcdPath, ec);
        auto rTomlNoRst = invoke({"formalrnm", "run", tomlStr.c_str(), "--no-reset", "--engine",
                                  "bmc", "--depth", "3", "--vcd", vcdStr.c_str()});
        CHECK(rTomlNoRst.code == 1);
        CHECK(rTomlNoRst.out.find("[FAIL] p_hier_cnt_bound") != std::string::npos);
        CHECK(std::filesystem::exists(vcdPath));

        // Overriding with explicit --reset sync_rst --reset-active-high proves p_sync_rst_eq_11!
        auto rTomlSync = invoke({"formalrnm", "run", tomlStr.c_str(), "--reset", "sync_rst",
                                 "--reset-active-high", "--property", "p_sync_rst_eq_11"});
        CHECK(rTomlSync.code == 0);
        CHECK(rTomlSync.out.find("[PROVEN] p_sync_rst_eq_11") != std::string::npos);

        std::filesystem::remove(vcdPath, ec);
        std::filesystem::remove(tomlPath, ec);
    }
}

TEST_CASE("CLI `export` subcommand emits SMT-LIB2, VMT, and CHC to stdout and files",
          "[cli][smt]") {
    auto rSmt = invoke({"formalrnm", "export", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                        "--depth", "4", "--property", "p_no_glitch_reset"});
    INFO("stderr:\n" << rSmt.err);
    CHECK(rSmt.code == 0);
    CHECK(rSmt.out.find("(set-logic ") != std::string::npos);
    CHECK(rSmt.out.find("(check-sat)") != std::string::npos);

    auto rVmt = invoke({"formalrnm", "export", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                        "--format", "vmt", "--property", "p_no_glitch_reset"});
    CHECK(rVmt.code == 0);
    CHECK(rVmt.out.find(":init true") != std::string::npos);
    CHECK(rVmt.out.find(":trans true") != std::string::npos);
    CHECK(rVmt.out.find(":invar-property 0") != std::string::npos);

    auto chcPath = std::filesystem::temp_directory_path() / "formalrnm_cli_export_test.smt2";
    std::error_code ec;
    std::filesystem::remove(chcPath, ec);
    const std::string chcStr = chcPath.string();
    auto rChc = invoke({"formalrnm", "export", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                        "--format", "chc", "--property", "p_no_glitch_reset", "-o",
                        chcStr.c_str()});
    CHECK(rChc.code == 0);
    CHECK(rChc.out.find("Wrote chc export to") != std::string::npos);
    REQUIRE(std::filesystem::exists(chcPath));
    {
        std::ifstream is(chcPath);
        std::string contents((std::istreambuf_iterator<char>(is)),
                             std::istreambuf_iterator<char>());
        CHECK(contents.find("(set-logic HORN)") != std::string::npos);
        CHECK(contents.find("(declare-fun Inv ") != std::string::npos);
    }
    std::filesystem::remove(chcPath, ec);

    // Export-only options rejected on `check`, and prover-only options rejected on `export`.
    auto rBad1 = invoke({"formalrnm", "check", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                         "--format", "vmt"});
    CHECK(rBad1.code == 2);
    auto rBad2 = invoke({"formalrnm", "export", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                         "--engine", "kinduction"});
    CHECK(rBad2.code == 2);
}
