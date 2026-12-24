// SPDX-License-Identifier: MIT
// Every key of the TOML job file: values that must be refused, and values that must arrive intact.

#include "session.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace formalrnm;

namespace {

/// Parses `[design] files = ["a.sv"]` with one more line in the given section.
JobConfig parseWith(const std::string& section, const std::string& line) {
    std::string text = "[design]\nfiles = [\"a.sv\"]\n";
    if (section != "design")
        text += "[" + section + "]\n";
    return parseJobToml(text + line + "\n");
}

} // namespace

TEST_CASE("Job file keys refuse values of the wrong type or range", "[session][toml]") {
    using Lines = std::vector<std::string>;
    for (const auto& [section, lines] : std::vector<std::pair<std::string, Lines>>{
             {"design",
              {"top = \"\"", "top = 3", "defines = \"A\"", "defines = [1]", "include_dirs = 1",
               "include_dirs = [true]", "params = 3", "params = {A = [1]}", "params = {A = inf}",
               "params = {A = nan}", "reset = \"\"", "reset = 1", "reset = \"!\"",
               "reset = \"none\"\nreset_active_low = true", "reset = \"r\"\nreset_active_low = 1",
               "reset_active_low = true", "auto_async_reset = 1", "multiclock = \"yes\"",
               "max_loop_iterations = 0", "max_loop_iterations = 100001",
               "max_loop_iterations = \"9\"", "max_inline_depth = 0", "max_inline_depth = 1025",
               "typo = 1"}},
             {"check",
              {"depth = 0", "depth = 100001", "depth = \"5\"", "depth = 2.5", "property = \"\"",
               "property = 1", "show_monitors = 1", "engine = 1", "engine = \"sat\"", "coi = 1",
               "vacuity = 0", "strict_vacuity = \"on\"", "simple_path = 1", "timeout_ms = -1",
               "timeout_ms = 86400001", "timeout_ms = \"1\"", "rlimit = -1", "rlimit = \"1\"",
               "jobs = -1", "jobs = 1025", "jobs = \"2\"", "typo = 1"}},
             {"output", {"vcd = \"\"", "vcd = 1", "dump_ir = 1", "typo = 1"}},
             {"typo", {"x = 1"}},
         }) {
        for (const auto& line : lines) {
            INFO("[" << section << "] " << line);
            CHECK_THROWS_AS(parseWith(section, line), std::runtime_error);
        }
    }
    CHECK_THROWS(parseJobToml("[design]\nfiles = [\"a.sv\"]\n[check]\ndepth = 1\n[bmc]\ndepth = 1\n"));
    CHECK_THROWS(parseJobToml("check = 1\n[design]\nfiles = [\"a.sv\"]\n"));
    CHECK_THROWS(parseJobToml("bmc = 1\n[design]\nfiles = [\"a.sv\"]\n"));
    CHECK_THROWS(parseJobToml("output = 1\n[design]\nfiles = [\"a.sv\"]\n"));
    CHECK_THROWS(parseJobToml("design = 1\n"));
}

TEST_CASE("Job file keys reach the options they name", "[session][toml]") {
    CHECK(parseWith("design", "multiclock = true").convert.multiClock);
    CHECK_FALSE(parseWith("design", "auto_async_reset = false").convert.autoAsyncReset);
    CHECK(parseWith("design", "max_loop_iterations = 7").convert.maxLoopIterations == 7);
    CHECK(parseWith("design", "max_inline_depth = 7").convert.maxInlineDepth == 7);
    CHECK_FALSE(parseWith("check", "simple_path = false").check.simplePath);
    CHECK_FALSE(parseWith("check", "coi = false").check.enableCoi);
    CHECK_FALSE(parseWith("check", "vacuity = false").check.checkVacuity);
    CHECK(parseWith("check", "strict_vacuity = true").check.strictVacuity);
    CHECK(parseWith("check", "show_monitors = true").check.showMonitors);
    CHECK(parseWith("check", "show_trace = true").check.showTrace);
    CHECK(parseWith("check", "timeout_ms = 7").check.timeoutMs == 7);
    CHECK(parseWith("check", "rlimit = 7").check.rlimit == 7);
    CHECK(parseWith("check", "jobs = 7").check.jobs == 7);
    CHECK(parseWith("check", "engine = \"spacer\"").check.engine == Engine::Spacer);
    CHECK(parseWith("bmc", "depth = 7").check.depth == 7);
    CHECK(parseWith("output", "dump_ir = true").dumpIr);

    const auto high = parseWith("design", "reset = \"rst\"\nreset_active_low = false");
    REQUIRE(high.convert.reset);
    CHECK(high.convert.reset->signal == "rst");
    CHECK_FALSE(high.convert.reset->activeLow);
    const auto low = parseWith("design", "reset = \"!rst_n\"");
    REQUIRE(low.convert.reset);
    CHECK(low.convert.reset->signal == "rst_n");
    CHECK(low.convert.reset->activeLow);
}

TEST_CASE("Real parameters keep their exact value and type", "[session][toml]") {
    for (const auto& [value, text] : std::vector<std::pair<std::string, std::string>>{
             {"1.2345678", "1.2345678"},
             {"1234567.5", "1234567.5"},
             {"0.1", "0.1"},
             {"-0.30000000000000004", "-0.30000000000000004"},
             {"2.0", "2.0"},
             {"-3.0", "-3.0"},
             {"3", "3"},
             {"\"8'hFF\"", "8'hFF"},
         }) {
        INFO(value);
        CHECK(parseWith("design.params", "V = " + value).frontend.params.at("V") == text);
    }

    // The proof must use the same number: `V` equals the literal and is a real.
    const auto dir = std::filesystem::temp_directory_path() /
                     ("formalrnm_job_config_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    for (const std::string value : {"1.2345678", "1234567.5", "2.0", "1e-9", "3.5e+20"}) {
        INFO(value);
        std::ofstream(dir / "m.sv") << "module m #(parameter V = 0.5) (input logic clk);\n"
                                    << "  p_eq: assert property (@(posedge clk) V == " << value
                                    << ");\n  p_real: assert property (@(posedge clk) V / 4 * 4 == "
                                    << value << ");\nendmodule\n";
        std::ofstream(dir / "j.toml") << "[design]\nfiles = [\"m.sv\"]\nparams = {V = " << value
                                      << "}\n[check]\ndepth = 1\n";
        Session s;
        s.applyJob(loadJobFile((dir / "j.toml").string()));
        REQUIRE(s.elaborate());
        CHECK(s.prove().allPassed());
    }
    std::filesystem::remove_all(dir);
}
