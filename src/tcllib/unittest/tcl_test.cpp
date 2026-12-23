// SPDX-License-Identifier: MIT
// Unit tests for the FormalRNM Tcl scripting and REPL layer.

#include "tcl_shell.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

using namespace formalrnm;

namespace {

struct TempTclFile {
    std::filesystem::path path;

    explicit TempTclFile(const std::string& content) {
        static const uint64_t procToken = []() {
            std::random_device rd;
            return (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
        }();
        static std::atomic<uint64_t> counter{0};
        auto dir = std::filesystem::temp_directory_path() / "formalrnm_tcl_tests";
        std::filesystem::create_directories(dir);
        path = dir / ("script_" + std::to_string(procToken) + "_" + std::to_string(++counter) +
                      ".tcl");
        std::ofstream os(path);
        REQUIRE(os.good());
        os << content;
    }

    ~TempTclFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }

    std::string str() const { return path.string(); }
};

} // namespace

TEST_CASE("TclShell executes staged read, elaborate, and configuration commands", "[tcl]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    REQUIRE(shell.eval("get_state"));
    CHECK(shell.lastResult() == "empty");

    const std::string svPath = FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv";
    REQUIRE(shell.eval("read {" + svPath + "}"));
    REQUIRE(shell.eval("set top [elaborate -top uvlo_monitor]"));
    CHECK(shell.lastResult() == "uvlo_monitor");
    CHECK(out.str().find("Elaborated top module: uvlo_monitor") != std::string::npos);

    REQUIRE(shell.eval("get_state"));
    CHECK(shell.lastResult() == "elaborated");
    REQUIRE(shell.eval("get_top"));
    CHECK(shell.lastResult() == "uvlo_monitor");

    // Configuring BMC parameters between elaborate and prove preserves elaboration.
    REQUIRE(shell.eval("set_depth 20"));
    CHECK(shell.lastResult() == "20");
    CHECK(shell.session().checkOptions().depth == 20);
    CHECK(shell.session().state() == Session::State::Elaborated);

    REQUIRE(shell.eval("set_engine kinduction"));
    CHECK(shell.lastResult() == "kinduction");
    CHECK(shell.session().checkOptions().engine == Engine::KInduction);
    REQUIRE(shell.eval("set_coi false"));
    CHECK(shell.session().checkOptions().enableCoi == false);
    REQUIRE(shell.eval("set_engine bmc"));
    REQUIRE(shell.eval("set_coi true"));
    CHECK_FALSE(shell.eval("set_engine bogus"));

    REQUIRE(shell.eval("select_property p_reset_when_low"));
    CHECK(shell.session().checkOptions().property == "p_reset_when_low");
    REQUIRE(shell.eval("set_show_monitors true"));
    CHECK(shell.session().checkOptions().showMonitors == true);
    REQUIRE(shell.eval("clear_property"));
    CHECK_FALSE(shell.session().checkOptions().property.has_value());

    // Frontend mutations invalidate elaboration.
    REQUIRE(shell.eval("set_param V_OFFSET 0.04"));
    REQUIRE(shell.eval("get_state"));
    CHECK(shell.lastResult() == "empty");
    CHECK(shell.session().frontendOptions().params.at("V_OFFSET") == "0.04");
    REQUIRE(shell.eval("elaborate -param V_HYST=0.06"));
    CHECK(shell.lastResult() == "uvlo_monitor");
    CHECK(shell.session().frontendOptions().params.at("V_HYST") == "0.06");

    REQUIRE(shell.eval("add_define EXTRA=1"));
    REQUIRE(shell.eval("get_state"));
    CHECK(shell.lastResult() == "empty");

    // Re-elaborate cleanly, convert, then reset.
    REQUIRE(shell.eval("elaborate"));
    CHECK(shell.lastResult() == "uvlo_monitor");
    REQUIRE(shell.eval("convert"));
    REQUIRE(shell.eval("get_state"));
    CHECK(shell.lastResult() == "converted");
    REQUIRE(shell.eval("reset"));
    REQUIRE(shell.eval("get_state"));
    CHECK(shell.lastResult() == "empty");
    REQUIRE(shell.eval("get_top"));
    CHECK(shell.lastResult().empty());
}

TEST_CASE("TclShell supports analyze/read_sv aliases and -define/-incdir flags", "[tcl]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    const std::string svPath = FORMALRNM_EXAMPLES_DIR "/dac_ramp_checker.sv";
    REQUIRE(shell.eval("analyze -define FOO=1 -incdir /tmp {" + svPath + "}"));
    CHECK(shell.session().frontendOptions().defines == std::vector<std::string>{"FOO=1"});
    CHECK(shell.session().frontendOptions().includeDirs == std::vector<std::string>{"/tmp"});

    REQUIRE(shell.eval("elaborate"));
    CHECK(shell.lastResult() == "dac_ramp_checker");
}

TEST_CASE("TclShell supports full Tcl control flow around FormalRNM commands", "[tcl]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    const std::string script = std::string(R"(
        set dir {)") + FORMALRNM_EXAMPLES_DIR + R"(}
        set tops {}
        foreach f {uvlo_monitor.sv dac_ramp_checker.sv hierarchical_pmic.sv} {
            reset
            read [file join $dir $f]
            lappend tops [elaborate]
        }
        join $tops ","
    )";

    INFO("lastResult: " << shell.lastResult());
    REQUIRE(shell.eval(script));
    CHECK(shell.lastResult() == "uvlo_monitor,dac_ramp_checker,hierarchical_pmic");
}

TEST_CASE("TclShell::evalFile executes .tcl scripts with $script_dir", "[tcl]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    TempTclFile script(std::string(R"(
        if {$script_dir eq ""} { error "script_dir not set" }
        read {)") + FORMALRNM_EXAMPLES_DIR + R"(/uvlo_monitor.sv}
        elaborate -top uvlo_monitor
        set_depth 12
        get_top
    )");

    REQUIRE(shell.evalFile(script.str()));
    CHECK(shell.lastResult() == "uvlo_monitor");
    CHECK(shell.session().checkOptions().depth == 12);
}

TEST_CASE("TclShell reports errors cleanly on bad scripts, usage, and files", "[tcl]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    CHECK_FALSE(shell.evalFile("/nonexistent/missing.tcl"));
    CHECK(shell.lastResult().find("unable to open") != std::string::npos);

    CHECK_FALSE(shell.eval("read"));
    CHECK_FALSE(shell.eval("read -bogus foo.sv"));
    CHECK_FALSE(shell.eval("set_depth 0"));
    CHECK_FALSE(shell.eval("set_depth not_a_number"));
    CHECK_FALSE(shell.eval("elaborate -unknown"));
    CHECK_FALSE(shell.eval("if {1} { unclosed_brace"));

    // Elaborating with no files staged must fail gracefully.
    CHECK_FALSE(shell.eval("elaborate"));
    CHECK_FALSE(shell.lastResult().empty());
}

TEST_CASE("TclShell::runRepl handles multiline commands, help, and quit", "[tcl]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    std::istringstream in(
        "help\n"
        "if {1} {\n"
        "    set x 42\n"
        "}\n"
        "expr {$x + 8}\n"
        "quit\n"
        "expr {999}\n"); // must not execute after quit

    int rc = shell.runRepl(in, "");
    CHECK(rc == 0);
    CHECK(err.str().empty());
    CHECK(out.str().find("FormalRNM Tcl commands:") != std::string::npos);
    CHECK(out.str().find("50\n") != std::string::npos);
    CHECK(out.str().find("999") == std::string::npos);
}

TEST_CASE("TclShell end-to-end read -> elaborate -> prove flow", "[tcl][e2e]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    const std::string script = std::string(R"(
        read {)") + FORMALRNM_EXAMPLES_DIR + R"(/uvlo_monitor.sv}
        elaborate -top uvlo_monitor
        set_depth 10
        set r1 [prove -property p_reset_when_low]
        set r2 [prove -engine kinduction -depth 5 -property p_reset_when_low]
        set r3 [prove -engine bmc -depth 10 -property p_no_glitch_reset]
        list $r1 $r2 $r3
    )";

    INFO("stderr:\n" << err.str() << "\nlastResult: " << shell.lastResult());
    REQUIRE(shell.eval(script));
    CHECK(shell.lastResult() == "PASS PROVEN FAIL");
}

TEST_CASE("TclShell supports set_vacuity, set_strict_vacuity, check_assumes, check_vacuity",
          "[tcl][e2e]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    const std::string script = std::string(R"(
        read {)") + FORMALRNM_EXAMPLES_DIR + R"(/uvlo_monitor.sv}
        elaborate -top uvlo_monitor
        set_vacuity true
        set_strict_vacuity false
        set a [check_assumes -depth 8]
        set v [check_vacuity -depth 8 -property p_reset_when_low]
        list $a $v
    )";

    INFO("stderr:\n" << err.str() << "\nlastResult: " << shell.lastResult());
    REQUIRE(shell.eval(script));
    CHECK(shell.lastResult() == "OK OK");

    CHECK_FALSE(shell.eval("set_vacuity not_a_bool"));
    CHECK_FALSE(shell.eval("set_strict_vacuity not_a_bool"));
    CHECK_FALSE(shell.eval("check_assumes -bogus"));
    CHECK_FALSE(shell.eval("check_vacuity -bogus"));
}

TEST_CASE("TclShell cover witnesses and strict vacuity end-to-end", "[tcl][e2e]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    const std::string script = std::string(R"(
        read {)") + FORMALRNM_DESIGNS_DIR + R"(/uvlo_cover_vacuity.sv}
        elaborate -top uvlo_cover_vacuity
        set c1 [prove -depth 6 -property c_uvlo_trips]
        set c2 [prove -depth 6 -property c_cnt_reaches_3]
        set p1 [prove -depth 6 -no_vacuity -property p_vacuous_negative_vdd]
        set_vacuity true
        set p2 [prove -depth 6 -strict_vacuity -property p_vacuous_negative_vdd]
        reset
        read {)" + FORMALRNM_DESIGNS_DIR + R"(/contradictory_assumes.sv}
        elaborate -top contradictory_assumes
        set a1 [check_assumes -depth 5]
        set v1 [check_vacuity -depth 5]
        list $c1 $c2 $p1 $p2 $a1 $v1
    )";

    INFO("stderr:\n" << err.str() << "\nlastResult: " << shell.lastResult());
    REQUIRE(shell.eval(script));
    CHECK(shell.lastResult() == "COVERED UNREACHABLE PASS FAIL UNSAT VACUOUS");
}

TEST_CASE("TclShell set_reset and clear_reset control explicit reset initialization", "[tcl]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    REQUIRE(shell.eval("set_reset rst_n -active_low"));
    CHECK(shell.lastResult() == "!rst_n");
    REQUIRE(shell.session().convertOptions().reset.has_value());
    CHECK(shell.session().convertOptions().reset->signal == "rst_n");
    CHECK(shell.session().convertOptions().reset->activeLow == true);

    REQUIRE(shell.eval("set_reset rst -active_high"));
    CHECK(shell.lastResult() == "rst");
    CHECK(shell.session().convertOptions().reset->signal == "rst");
    CHECK(shell.session().convertOptions().reset->activeLow == false);

    REQUIRE(shell.eval("set_reset -none"));
    CHECK(shell.lastResult() == "none");
    CHECK_FALSE(shell.session().convertOptions().reset.has_value());
    CHECK_FALSE(shell.session().convertOptions().autoAsyncReset);

    REQUIRE(shell.eval("clear_reset"));
    CHECK_FALSE(shell.session().convertOptions().reset.has_value());
    CHECK(shell.session().convertOptions().autoAsyncReset);

    CHECK_FALSE(shell.eval("set_reset"));
    CHECK_FALSE(shell.eval("set_reset rst_n -bogus"));
}

TEST_CASE("TclShell preserves Tcl channel read, exposes ::frnm namespace, and avoids dump_ir double-print",
          "[tcl]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    // 1. Standard Tcl file channel I/O (`read $fh`, `read -nonewline $fh`) must still work!
    TempTclFile dataFile("hello_tcl_channel\n");
    std::string ioScript = "set fh [open {" + dataFile.str() +
                           "} r]; set a [read -nonewline $fh]; close $fh; "
                           "set fh2 [open {" + dataFile.str() +
                           "} r]; set b [read $fh2 5]; close $fh2; "
                           "list $a $b";
    INFO("err: " << shell.lastResult());
    REQUIRE(shell.eval(ioScript));
    CHECK(shell.lastResult() == "hello_tcl_channel hello");

    // 2. Qualified `frnm::read` and global `read` still stage SV files cleanly.
    const std::string svPath = FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv";
    REQUIRE(shell.eval("frnm::read {" + svPath + "}"));
    REQUIRE(shell.eval("frnm::elaborate -top uvlo_monitor"));
    CHECK(shell.lastResult() == "uvlo_monitor");

    // 3. `dump_ir` returns IR without printing to stdout (so `puts [dump_ir]` prints once).
    out.str("");
    out.clear();
    REQUIRE(shell.eval("set ir_text [dump_ir]; string length $ir_text"));
    CHECK(std::stoi(shell.lastResult()) > 20);
    CHECK(out.str().empty());

    REQUIRE(shell.eval("dump_ir -print"));
    CHECK(out.str().find("transition system 'uvlo_monitor'") != std::string::npos);

    // 4. Unified option setters + get_option/set_option + `prove -rlimit` -> UNKNOWN.
    REQUIRE(shell.eval("set_timeout 2500"));
    CHECK(shell.session().checkOptions().timeoutMs == 2500);
    REQUIRE(shell.eval("set_rlimit 100000"));
    CHECK(shell.session().checkOptions().rlimit == 100000);
    REQUIRE(shell.eval("set_jobs 2"));
    CHECK(shell.session().checkOptions().jobs == 2);
    REQUIRE(shell.eval("set_simple_path false"));
    CHECK(shell.session().checkOptions().simplePath == false);
    REQUIRE(shell.eval("set_max_loop_iterations 128"));
    CHECK(shell.session().convertOptions().maxLoopIterations == 128);
    REQUIRE(shell.eval("set_max_inline_depth 8"));
    CHECK(shell.session().convertOptions().maxInlineDepth == 8);
    REQUIRE(shell.eval("set_multiclock 1"));
    CHECK(shell.session().convertOptions().multiClock);
    REQUIRE(shell.eval("set_multiclock 0"));
    REQUIRE(shell.eval("set_option jobs 4"));
    REQUIRE(shell.eval("get_option jobs"));
    CHECK(shell.lastResult() == "4");

    // Tiny rlimit triggers UNKNOWN result cleanly.
    REQUIRE(shell.eval("set_timeout 0; set_simple_path true; set_reset rst_n -active_low"));
    REQUIRE(shell.eval("prove -depth 4 -rlimit 1 -property p_no_glitch_reset"));
    CHECK(shell.lastResult() == "UNKNOWN");
}

TEST_CASE("TclShell stress: all registered SessionOptionSpecs and interleaved channel I/O",
          "[tcl][stress]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    // 1. Interleave two open Tcl channels alongside SV staging in one script.
    TempTclFile f1("alpha_beta_gamma\n");
    TempTclFile f2("1234567890\n");
    std::string script =
        "set c1 [open {" + f1.str() + "} r]\n"
        "set c2 [open {" + f2.str() + "} r]\n"
        "set p1 [read $c1 5]\n"
        "frnm::read {" FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv}\n"
        "set p2 [read $c2 4]\n"
        "read -nonewline $c1\n"
        "set rest2 [read -nonewline $c2]\n"
        "close $c1; close $c2\n"
        "set top [elaborate -top uvlo_monitor]\n"
        "list $p1 $p2 $rest2 $top\n";
    INFO("err: " << shell.lastResult());
    REQUIRE(shell.eval(script));
    CHECK(shell.lastResult() == "alpha 1234 567890 uvlo_monitor");

    // 2. Every option in sessionOptionSpecs() must be callable via BOTH `get_option`/`set_option`
    //    AND its auto-registered Tcl setter command (and `::frnm::` qualified form).
    for (const auto& spec : sessionOptionSpecs()) {
        std::string curVal = spec.get(shell.session());
        REQUIRE(shell.eval("get_option " + std::string(spec.name)));
        CHECK(shell.lastResult() == curVal);
        REQUIRE(shell.eval("set_option " + std::string(spec.name) + " " + curVal));
        REQUIRE(shell.eval(std::string(spec.tclCommand) + " " + curVal));
        REQUIRE(shell.eval("::frnm::" + std::string(spec.tclCommand) + " " + curVal));
    }
}

TEST_CASE("TclShell export_smt2 and write_smt2 commands export SMT2, VMT, and CHC", "[tcl][smt]") {
    std::ostringstream out, err;
    TclShell shell(out, err);

    REQUIRE(shell.eval("read_sv {" FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv}"));
    REQUIRE(shell.eval("elaborate -top uvlo_monitor"));

    REQUIRE(shell.eval("export_smt2 -depth 3 -property p_no_glitch_reset"));
    CHECK(shell.lastResult().find("(check-sat)") != std::string::npos);

    REQUIRE(shell.eval("export_smt2 -format vmt -property p_no_glitch_reset"));
    CHECK(shell.lastResult().find(":invar-property 0") != std::string::npos);

    auto chcPath = std::filesystem::temp_directory_path() / "formalrnm_tcl_export_test.smt2";
    std::error_code ec;
    std::filesystem::remove(chcPath, ec);

    REQUIRE(shell.eval("write_smt2 {" + chcPath.string() +
                       "} -format chc -property p_no_glitch_reset"));
    REQUIRE(std::filesystem::exists(chcPath));
    {
        std::ifstream is(chcPath);
        std::string contents((std::istreambuf_iterator<char>(is)),
                             std::istreambuf_iterator<char>());
        CHECK(contents.find("(set-logic HORN)") != std::string::npos);
    }
    std::filesystem::remove(chcPath, ec);
}
