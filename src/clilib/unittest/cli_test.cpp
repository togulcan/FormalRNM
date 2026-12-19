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
    CHECK(cmd.job.bmc.depth == 12);
    CHECK(cmd.job.bmc.engine == Engine::KInduction);
    CHECK(cmd.job.bmc.enableCoi == false);
    CHECK(cmd.job.bmc.property == "p_ok");
    CHECK(cmd.job.bmc.showMonitors == true);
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
    CHECK(cmd.overrideDepth == 20);
    CHECK(cmd.overrideEngine == Engine::KInduction);
    CHECK(cmd.overrideEnableCoi == false);
    CHECK(cmd.overrideProperty == "p_reset_when_low");
    CHECK(cmd.overrideVcd == "cex.vcd");
    CHECK(cmd.overrideDumpIr == true);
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
        auto r = invoke({"formalrnm", "check", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                         "--depth", "10", "--property", "p_no_glitch_reset"});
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
        CHECK(cmd.job.bmc.engine == Engine::KInduction);

        std::ostringstream out, err;
        int rc = CliRunner(out, err).execute(cmd);
        CHECK(rc == 0);
        CHECK(out.str().find("[PROVEN] p_reset_when_low") != std::string::npos);
    }

    SECTION("CLI --no-vacuity and --strict-vacuity flags and elaborate rejection") {
        std::vector<const char*> args{"formalrnm", "check", FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv",
                                      "--no-vacuity", "--strict-vacuity"};
        auto cmd = CliParser().parse(static_cast<int>(args.size()), args.data());
        CHECK_FALSE(cmd.job.bmc.checkVacuity);
        CHECK(cmd.job.bmc.strictVacuity);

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
        CHECK(runCmd.overrideCheckVacuity == false);
        CHECK(runCmd.overrideStrictVacuity == true);

        std::vector<const char*> badRunTcl{"formalrnm", "run", "script.tcl", "--strict-vacuity"};
        CHECK_THROWS_AS(CliParser().parse(static_cast<int>(badRunTcl.size()), badRunTcl.data()),
                        std::runtime_error);
    }

    SECTION("CLI e2e cover witnesses, vacuity warning, and strict vacuity exit codes") {
        auto rCov = invoke({"formalrnm", "check", FORMALRNM_DESIGNS_DIR "/uvlo_cover_vacuity.sv",
                            "--depth", "6", "--property", "c_uvlo_trips"});
        CHECK(rCov.code == 0);
        CHECK(rCov.out.find("[COVERED] c_uvlo_trips") != std::string::npos);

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
    }
}
