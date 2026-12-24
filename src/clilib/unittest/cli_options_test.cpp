// SPDX-License-Identifier: MIT
// Option tables for the CLI: which command accepts which option, that every option has an effect,
// and that `run job.toml <options>` does the same as `check design.sv <options>`.

#include "cli.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace formalrnm;

namespace {

using Args = std::vector<std::string>;

struct Output {
    int code = -1;
    std::string out, err;
};

Output invoke(const Args& args) {
    std::vector<const char*> argv{"formalrnm"};
    for (const auto& a : args)
        argv.push_back(a.c_str());
    std::ostringstream out, err;
    const int code = runCli(static_cast<int>(argv.size()), argv.data(), out, err);
    return {code, out.str(), err.str()};
}

CliCommand parse(const Args& args) {
    std::vector<const char*> argv{"formalrnm"};
    for (const auto& a : args)
        argv.push_back(a.c_str());
    return parseCliArgs(static_cast<int>(argv.size()), argv.data());
}

Args operator+(Args a, const Args& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

std::string str(const Args& args) {
    std::string s;
    for (const auto& a : args)
        s += a + " ";
    return s;
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

struct TempDir {
    std::filesystem::path path;
    TempDir() :
        path(std::filesystem::temp_directory_path() /
             ("formalrnm_cli_options_" + std::to_string(std::random_device{}()))) {
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& text) const {
        std::ofstream(path / name) << text;
        return (path / name).string();
    }
};

struct Option {
    std::string name;
    std::string value; ///< Empty for a flag.
    std::string commands; ///< Commands that accept it: c(heck), e(xport), r(un), l (elaborate).
    std::string badValue = {}; ///< A value that must be refused.
};

const std::vector<Option> kOptions = {
    {"--top", "m", "cel"},
    {"--define", "X=1", "cel"},
    {"--include", ".", "cel"},
    {"--param", "W=1", "cel", "W"},
    {"--reset", "rst", "cer", "!"},
    {"--no-reset", "", "cer"},
    {"--depth", "3", "cer", "0"},
    {"-k", "3", "cer", "3x"},
    {"--engine", "spacer", "cr", "sat"},
    {"--kinduction", "", "cr"},
    {"--no-coi", "", "cer"},
    {"--no-vacuity", "", "cr"},
    {"--strict-vacuity", "", "cr"},
    {"--no-simple-path", "", "cr"},
    {"--timeout", "5", "cr", "86400001"},
    {"--rlimit", "5", "cr", "-1"},
    {"--jobs", "2", "cr", "1025"},
    {"-j", "2", "cr", ""},
    {"--multiclock", "", "cer"},
    {"--max-loop-iterations", "9", "cer", "100001"},
    {"--max-inline-depth", "9", "cer", "1025"},
    {"--property", "p", "cer"},
    {"--vcd", "x.vcd", "cr"},
    {"--dump-ir", "", "cr"},
    {"--show-trace", "", "cr"},
    {"--show-monitors", "", "cr"},
    {"--format", "vmt", "e", "btor"},
    {"--output", "x", "e"},
    {"--logic", "ALL", "e"},
    {"--get-model", "", "e"},
};

} // namespace

TEST_CASE("Each option is accepted by exactly the commands that use it", "[cli]") {
    const std::string usage = invoke({"--help"}).out;
    for (const auto& opt : kOptions) {
        const Args use = opt.value.empty() ? Args{opt.name} : Args{opt.name, opt.value};
        INFO(str(use));
        CHECK(contains(usage, opt.name));
        for (const auto& [letter, command, file] :
             std::vector<std::tuple<char, std::string, std::string>>{{'c', "check", "a.sv"},
                                                                     {'e', "export", "a.sv"},
                                                                     {'r', "run", "a.toml"},
                                                                     {'l', "elaborate", "a.sv"}}) {
            INFO(command);
            const Args line = Args{command, file} + use;
            if (contains(opt.commands, std::string(1, letter)))
                CHECK_NOTHROW(parse(line));
            else
                CHECK_THROWS(parse(line));
        }
        const std::string command = contains(opt.commands, "c") ? "check" : "export";
        if (!opt.value.empty())
            CHECK_THROWS(parse({command, "a.sv", opt.name}));
        if (!opt.badValue.empty())
            CHECK_THROWS(parse({command, "a.sv", opt.name, opt.badValue}));
        // A Tcl script sets its own options, so none may be dropped silently.
        if (contains(opt.commands, "r"))
            CHECK_THROWS(parse(Args{"run", "a.tcl"} + use));
    }
    CHECK(parse({"run", "a.tcl"}).kind == CliCommand::Kind::RunTcl);
}

TEST_CASE("Malformed command lines are refused with exit code 2", "[cli]") {
    for (const Args& line : std::vector<Args>{
             {"frobnicate"},
             {"check"},
             {"export"},
             {"elaborate"},
             {"run"},
             {"run", "a.toml", "b.toml"},
             {"tcl"},
             {"tcl", "a.tcl", "b.tcl"},
             {"-f"},
             {"a.tcl", "extra"},
             {"shell", "extra"},
             {"check", "a.sv", "--unknown"},
             {"check", "a.sv", "--reset", ""},
             {"check", "a.sv", "--reset-active-low"},
             {"check", "a.sv", "--no-reset", "--reset", "r"},
             {"run", "a.toml", "--no-reset", "--reset", "r"},
             {"run", "a.toml", "--no-reset", "--reset-active-high"},
             {"run", "no_such_file.toml"},
             {"no_such_file.tcl"},
             {"check", "no_such_file.sv"},
             {"export", "no_such_file.sv"},
             {"elaborate", "no_such_file.sv"},
         }) {
        INFO(str(line));
        const auto res = invoke(line);
        CHECK(res.code == 2);
        CHECK(!res.err.empty());
        CHECK(!contains(res.out, "[PASS]"));
    }
    // --help wins wherever it appears.
    CHECK(invoke({"check", "a.sv", "--help"}).code == 0);
}

TEST_CASE("run with overrides prints the same as check with the same options", "[cli][e2e]") {
    TempDir tmp;
    // Every option below changes the output of this design.
    const std::string sv = tmp.write("m.sv", R"(
module m (input logic clk, rst, rst_n, a, input logic [7:0] big);
  logic [3:0] n, k;
  always_ff @(posedge clk or posedge rst) if (rst) n <= 4'd3; else n <= n + 4'd1;
  always_ff @(posedge clk) if (!rst_n) k <= 4'd5; else k <= k;
  logic odd;
  function automatic logic [3:0] f2(input logic [3:0] x); return x + 4'd1; endfunction
  function automatic logic [3:0] f1(input logic [3:0] x); return f2(x); endfunction
  always_comb begin odd = 1'b0; for (int i = 0; i < 8; i++) odd = odd ^ big[i]; end
  p_n:    assert property (@(posedge clk) disable iff (rst) n != 4'd6);
  p_k:    assert property (@(posedge clk) disable iff (!rst_n) f1(k) == 4'd6);
  p_vac:  assert property (@(posedge clk) (a && !a) |-> n == 4'd0);
  p_past: assert property (@(posedge clk) disable iff (rst) $past(n) == n || n != 4'd4 || $past(rst));
  c_n:    cover property (@(posedge clk) n == 4'd9);
endmodule
)");
    // The job file says the opposite wherever possible.
    const std::string base = tmp.write("base.toml", "[design]\nfiles = [\"m.sv\"]\n\n"
                                                    "[check]\ndepth = 5\nshow_trace = true\n");
    const auto plain = invoke({"check", sv, "--depth", "5", "--show-trace"});
    INFO(plain.out << plain.err);
    CHECK(contains(plain.out, "\ncycle | "));
    CHECK_FALSE(contains(invoke({"check", sv, "--depth", "5"}).out, " | "));
    REQUIRE(contains(plain.out, "[FAIL] p_n "));
    CHECK(invoke({"run", base}).out == plain.out);

    struct Case {
        Args options;
        bool changesOutput = true;
    };
    for (const Case& c : std::vector<Case>{
             {{"--depth", "3"}},
             {{"--depth", "8"}},
             {{"--engine", "kinduction"}},
             {{"--kinduction"}},
             {{"--engine", "spacer"}},
             {{"--no-coi"}},
             {{"--no-vacuity"}},
             {{"--strict-vacuity"}, false}, // changes the exit code, see below
             {{"--kinduction", "--no-simple-path"}},
             {{"--property", "p_k"}},
             {{"--property", "c_n", "--depth", "8"}},
             {{"--dump-ir"}},
             {{"--show-monitors"}},
             {{"--multiclock"}},
             {{"--reset", "rst", "--reset-active-high"}, false}, // as inferred
             {{"--reset", "!rst_n"}},
             {{"--reset", "rst_n", "--reset-active-low"}},
             {{"--no-reset"}},
             {{"--rlimit", "1"}},
             {{"--jobs", "3"}, false},
             {{"--timeout", "60000"}, false},
             {{"--max-loop-iterations", "7"}},
             {{"--max-loop-iterations", "8"}, false},
             {{"--max-inline-depth", "1"}},
             {{"--max-inline-depth", "2"}, false},
         }) {
        INFO(str(c.options));
        const auto direct = invoke(Args{"check", sv, "--depth", "5", "--show-trace"} + c.options);
        const auto viaJob = invoke(Args{"run", base} + c.options);
        CHECK(viaJob.code == direct.code);
        CHECK(viaJob.out == direct.out);
        CHECK(viaJob.err == direct.err);
        CHECK((direct.out != plain.out) == c.changesOutput);
    }

    for (const Args& cmd : std::vector<Args>{{"check", sv, "--depth", "5"}, {"run", base}}) {
        CHECK(invoke(cmd + Args{"--property", "p_vac"}).code == 0);
        CHECK(invoke(cmd + Args{"--property", "p_vac", "--strict-vacuity"}).code == 1);
        CHECK(invoke(cmd + Args{"--property", "p_vac", "--strict-vacuity", "--no-vacuity"}).code ==
              0);
    }

    // `!name` means active-low, whatever polarity the job file gives for its own reset.
    const std::string high = tmp.write("high.toml", "[design]\nfiles = [\"m.sv\"]\n"
                                                    "reset = \"rst\"\nreset_active_low = false\n\n"
                                                    "[check]\ndepth = 5\n");
    CHECK(invoke({"run", high, "--reset", "!rst_n"}).out ==
          invoke({"check", sv, "--depth", "5", "--reset", "!rst_n"}).out);
    CHECK(invoke({"run", high, "--reset-active-low"}).out ==
          invoke({"check", sv, "--depth", "5", "--reset", "!rst"}).out);

    // Files written by options.
    const auto vcd = [&](const Args& line, const std::string& name) {
        const std::string path = (tmp.path / name).string();
        CHECK(contains(invoke(line + Args{"--vcd", path}).out, "Wrote counterexample VCD"));
        std::ifstream is(path);
        return std::string(std::istreambuf_iterator<char>(is), {});
    };
    const std::string wave = vcd({"check", sv, "--depth", "5"}, "a.vcd");
    CHECK(contains(wave, "$enddefinitions"));
    CHECK(vcd({"run", base}, "b.vcd") == wave);
}

TEST_CASE("export options change the script as documented", "[cli][e2e]") {
    TempDir tmp;
    const std::string sv = tmp.write("m.sv", R"(
module m (input logic clk, a, output logic q, r);
  initial q = 1'b0;
  always_ff @(posedge clk) begin q <= a; r <= a; end
  p_q: assert property (@(posedge clk) !q);
endmodule
)");
    const Args base{"export", sv, "--depth", "2"};
    const auto plain = invoke(base);
    REQUIRE(plain.code == 0);
    CHECK(contains(plain.out, "(set-logic QF_BV)"));
    CHECK(contains(plain.out, "q@1 "));
    CHECK(!contains(plain.out, "q@2 "));
    CHECK(!contains(plain.out, "r@0 "));
    CHECK(!contains(plain.out, "(get-model)"));
    CHECK(contains(invoke(base + Args{"--logic", "ALL"}).out, "(set-logic ALL)"));
    CHECK(contains(invoke(base + Args{"--get-model"}).out, "(get-model)"));
    CHECK(contains(invoke(base + Args{"--no-coi"}).out, "r@0 "));
    CHECK(contains(invoke(base + Args{"--format", "chc"}).out, "(set-logic HORN)"));
    CHECK(contains(invoke(base + Args{"--format", "vmt"}).out, ":invar-property"));
    CHECK(contains(invoke(base + Args{"--multiclock"}).out, "clk@0"));
    CHECK(invoke(base + Args{"--property", "nope"}).code == 2);

    const std::string path = (tmp.path / "out.smt2").string();
    const auto toFile = invoke(base + Args{"-o", path});
    CHECK(toFile.code == 0);
    std::ifstream is(path);
    CHECK(std::string(std::istreambuf_iterator<char>(is), {}) == plain.out);
}

TEST_CASE("Output counts ticks in multi-clock mode and cycles otherwise", "[cli][e2e]") {
    TempDir tmp;
    // A failure, a cover, an undriven bit, and an X value.
    const std::string traces = tmp.write("traces.sv", R"(
module m (input logic clk, input logic d, output logic [1:0] q, output logic x);
  logic r = 0;
  always_ff @(posedge clk) r <= 1'b1;
  assign q[0] = r;
  assign x = d ? r : 1'bx;
  p_fail: assert property (@(posedge clk) !r);
  p_bits: assert property (@(posedge clk) q[1] || x);
  c_hit:  cover property (@(posedge clk) r);
endmodule
)");
    // Contradictory assumptions. (A conflict that needs clock edges would not do: in multi-clock
    // mode the clock can stop before it.)
    const std::string conflict = tmp.write("conflict.sv", R"(
module m (input logic clk);
  logic [2:0] n = 0;
  always_ff @(posedge clk) n <= n + 3'd1;
  always_comb assume (n > 3'd3);
  always_comb assume (n < 3'd2);
  p_dead: assert property (@(posedge clk) n == 3'd5 |-> n[0]);
endmodule
)");
    const auto check = [](const Output& res, bool multiClock, const std::string& expected) {
        INFO(res.out << res.err);
        const std::string mine = multiClock ? "tick" : "cycle";
        const std::string other = multiClock ? "cycle" : "tick";
        CHECK(contains(res.out, expected + mine));
        for (const auto& text : {res.out, res.err}) {
            CHECK(!contains(text, other));
            CHECK(!contains(text, other == "tick" ? "Tick" : "Cycle"));
        }
    };
    for (const bool multiClock : {false, true}) {
        const Args mode = multiClock ? Args{"--multiclock"} : Args{};
        for (const Args& engine : {Args{}, Args{"--no-coi"}, Args{"--kinduction"},
                                   Args{"--engine", "spacer"}}) {
            const Args options = Args{"--depth", "6", "--show-trace"} + engine + mode;
            INFO(str(options));
            const auto res = invoke(Args{"check", traces} + options);
            check(res, multiClock, "[FAIL] p_fail (traces.sv:7) at ");
            check(res, multiClock, "[COVERED] c_hit (traces.sv:9) at ");
            check(res, multiClock, "\n"); // table header
            CHECK(contains(res.out, multiClock ? "arbitrary values each tick"
                                               : "arbitrary values each cycle"));
            check(invoke(Args{"check", conflict} + options), multiClock,
                  "assumptions become unsatisfiable at ");
        }
        check(invoke(Args{"export", traces, "--depth", "2"} + mode), multiClock, "Depth: 2 ");
    }
}
