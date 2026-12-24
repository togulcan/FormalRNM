// SPDX-License-Identifier: MIT
// Usage of every Tcl command: wrong calls must fail with a Tcl error and change nothing, and each
// option of `prove` and of the export commands must do what the matching `set_*` command does.

#include "option_registry.hpp"
#include "tcl_shell.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace formalrnm;

namespace {

const std::string kDesign = FORMALRNM_DESIGNS_DIR "/unreachable_loop_fsm.sv";

struct Shell {
    std::ostringstream out, err;
    TclShell tcl{out, err};

    std::string ok(const std::string& script) {
        INFO(script);
        const bool success = tcl.eval(script);
        INFO(tcl.lastResult());
        REQUIRE(success);
        return tcl.lastResult();
    }
    std::string fail(const std::string& script) {
        INFO(script);
        CHECK_FALSE(tcl.eval(script));
        CHECK_FALSE(tcl.lastResult().empty());
        return tcl.lastResult();
    }
    std::string options() {
        std::string all;
        for (const auto& spec : optionSpecs())
            all += ok("get_option " + std::string(spec.name)) + " ";
        return all;
    }
};

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

} // namespace

TEST_CASE("Tcl commands refuse wrong arguments", "[tcl]") {
    Shell sh;
    sh.ok("read_sv " + kDesign);
    sh.ok("elaborate");
    const std::string before = sh.options();

    for (const char* call : {
             "read_sv", "read_sv -define", "read_sv -incdir", "read_sv -bogus x.sv",
             "elaborate -top", "elaborate -param", "elaborate -param NOVALUE",
             "elaborate -param =1", "elaborate -param A=", "elaborate -bogus", "set_top",
             "set_top a b", "set_param A", "set_param A 1 2", "clear_params x", "add_define",
             "add_define A B", "add_include", "add_include a b", "set_reset", "set_reset a b c",
             "set_reset -none x", "set_reset rst -sideways", "clear_reset x", "set_option depth",
             "set_option nope 1", "get_option", "get_option nope", "select_property",
             "select_property a b", "clear_property x", "convert x", "dump_ir -bogus",
             "check_assumes -depth", "check_assumes -depth 0", "check_assumes -bogus",
             "check_vacuity -depth", "check_vacuity -property", "check_vacuity -bogus",
             "prove -depth", "prove -depth 0", "prove -depth x", "prove -property",
             "prove -engine", "prove -engine sat", "prove -timeout", "prove -timeout x",
             "prove -rlimit", "prove -rlimit -1", "prove -jobs", "prove -jobs x", "prove -vcd",
             "prove -bogus", "write_vcd", "write_vcd a -property", "write_vcd a -bogus",
             "write_smt2", "write_smt2 a -format", "write_smt2 a -format btor",
             "write_smt2 a -depth", "write_smt2 a -property", "write_smt2 a -logic",
             "write_smt2 a -bogus", "export_smt2 -format", "export_smt2 -format btor",
             "export_smt2 -depth", "export_smt2 -depth 0", "export_smt2 -property",
             "export_smt2 -logic", "export_smt2 -bogus", "get_state x", "get_top x", "reset x",
             "help x", "quit x", "no_such_command",
         })
        sh.fail(call);
    for (const auto& spec : optionSpecs()) {
        const std::string cmd(spec.tclCommand);
        CHECK(contains(sh.fail(cmd), "usage: " + cmd));
        sh.fail(cmd + " 1 2");
        sh.fail(cmd + " nonsense");
        sh.fail("set_option " + std::string(spec.name) + " nonsense");
    }
    CHECK(sh.options() == before);
    CHECK(sh.ok("get_state") == "elaborated");
    CHECK(contains(sh.fail("read_sv -DX=1"), "at least one"));
}

TEST_CASE("Options of prove act like the set commands", "[tcl][e2e]") {
    for (const auto& [option, setter] : std::vector<std::pair<std::string, std::string>>{
             {"-depth 3", "set_depth 3"},
             {"-property p_never_bad_state", "select_property p_never_bad_state"},
             {"-engine kinduction", "set_engine kinduction"},
             {"-engine spacer", "set_engine spacer"},
             {"-no_coi", "set_coi 0"},
             {"-no_vacuity", "set_vacuity 0"},
             {"-strict_vacuity", "set_strict_vacuity 1"},
             {"-engine kinduction -no_simple_path", "set_engine kinduction; set_simple_path 0"},
             {"-timeout 60000", "set_timeout 60000"},
             {"-rlimit 1", "set_rlimit 1"},
             {"-jobs 2", "set_jobs 2"},
             {"-show_trace", "set_show_trace 1"},
             {"-show_trace -show_monitors", "set_show_trace 1; set_show_monitors 1"},
         }) {
        INFO(option);
        Shell viaOption, viaSetter;
        const std::string load = "read_sv " + kDesign + "; elaborate; set_depth 6";
        viaOption.ok(load);
        viaSetter.ok(load);
        viaSetter.ok(setter);
        CHECK(viaOption.ok("prove " + option) == viaSetter.ok("prove"));
        CHECK(viaOption.out.str() == viaSetter.out.str());
        CHECK(viaOption.options() == viaSetter.options());
    }
}

TEST_CASE("prove returns one word for each kind of result", "[tcl][e2e]") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("formalrnm_tcl_words_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "m.sv").string();
    std::ofstream(path) << R"(
module m (input logic clk, input logic [7:0] a, b);
  logic [3:0] n = 0;
  always_ff @(posedge clk) n <= n + 4'd1;
  p_true:  assert property (@(posedge clk) n + 5'd0 <= 5'd15);
  p_late:  assert property (@(posedge clk) n != 4'd9);
  p_fail:  assert property (@(posedge clk) n != 4'd2);
  p_hard:  assert property (@(posedge clk) (a * b != 16'd62615) || a == 8'd1 || b == 8'd1);
  c_hit:   cover property (@(posedge clk) n == 4'd2);
  c_miss:  cover property (@(posedge clk) n == 4'd9);
endmodule
)";
    Shell sh;
    sh.ok("read_sv " + path + "; elaborate");
    const auto word = [&](const std::string& options) { return sh.ok("prove " + options); };
    CHECK(word("-depth 4 -property p_late") == "PASS");
    CHECK(word("-depth 4 -property p_fail") == "FAIL");
    CHECK(word("-depth 4 -property c_hit") == "COVERED");
    CHECK(word("-depth 4 -property c_miss") == "UNREACHABLE");
    CHECK(word("-depth 4 -property p_true -engine kinduction") == "PROVEN");
    CHECK(word("-depth 4 -property p_hard -engine bmc -rlimit 1") == "UNKNOWN");
    sh.ok("clear_property; set_rlimit 0");
    CHECK(word("-depth 4") == "FAIL");

    // Trace and script files.
    const std::string vcd = (dir / "a.vcd").string(), smt = (dir / "a.smt2").string();
    CHECK(sh.ok("write_vcd " + vcd + " -property p_fail") == "1");
    CHECK(std::filesystem::file_size(vcd) > 0);
    CHECK(sh.ok("write_vcd " + vcd + " -property p_late") == "0");
    CHECK(contains((sh.ok("prove -property p_fail -vcd " + vcd), sh.out.str()),
                   "Wrote trace VCD to " + vcd));
    sh.ok("clear_property");
    for (const char* options : {"", "-depth 2", "-format chc", "-format vmt", "-no_coi",
                                "-property p_fail", "-logic ALL", "-get_model"}) {
        INFO(options);
        const std::string text = sh.ok("export_smt2 " + std::string(options));
        sh.ok("write_smt2 " + smt + " " + options);
        std::ifstream is(smt);
        CHECK(std::string(std::istreambuf_iterator<char>(is), {}) == text);
        CHECK((text == sh.ok("export_smt2")) == (std::string(options).empty()));
    }
    CHECK(sh.ok("check_assumes -depth 3") == "OK");
    std::filesystem::remove_all(dir);
}

TEST_CASE("Assumption and vacuity checks count ticks in multi-clock mode", "[tcl][e2e]") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("formalrnm_tcl_ticks_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "m.sv").string();
    std::ofstream(path) << R"(
module m (input logic clk);
  logic [2:0] n = 0;
  always_ff @(posedge clk) n <= n + 3'd1;
`ifdef CONFLICT
  always_comb assume (n > 3'd3);
  always_comb assume (n < 3'd2);
`endif
  p_one: assert property (@(posedge clk) n == 3'd1 |-> n[0]);
endmodule
)";
    for (const bool multiClock : {false, true}) {
        const std::string step = multiClock ? "tick " : "cycle ";
        Shell sh;
        const std::string mode = std::string("; set_multiclock ") + (multiClock ? "1" : "0");
        sh.ok("read_sv " + path + mode + "; elaborate");
        sh.ok("check_vacuity -depth 6");
        sh.ok("reset; read_sv -DCONFLICT " + path + mode + "; elaborate");
        CHECK(sh.ok("check_assumes -depth 6") == "UNSAT");
        const std::string text = sh.out.str();
        INFO(text);
        CHECK(contains(text, "[UNSAT] Assumptions conflict at " + step));
        CHECK(contains(text, "first triggered at " + step));
        CHECK(!contains(text, multiClock ? "cycle" : "tick"));
    }
    std::filesystem::remove_all(dir);
}
