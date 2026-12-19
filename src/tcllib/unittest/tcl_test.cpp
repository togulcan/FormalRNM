// SPDX-License-Identifier: MIT
// Unit tests for the FormalRNM Tcl scripting and REPL layer.

#include "tcl_shell.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace formalrnm;

namespace {

struct TempTclFile {
    std::filesystem::path path;

    explicit TempTclFile(const std::string& content) {
        static std::atomic<uint64_t> counter{0};
        auto dir = std::filesystem::temp_directory_path() / "formalrnm_tcl_tests";
        std::filesystem::create_directories(dir);
        path = dir / ("script_" + std::to_string(++counter) + ".tcl");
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
    CHECK(shell.session().bmcOptions().depth == 20);
    CHECK(shell.session().state() == Session::State::Elaborated);

    REQUIRE(shell.eval("set_engine kinduction"));
    CHECK(shell.lastResult() == "kinduction");
    CHECK(shell.session().bmcOptions().engine == Engine::KInduction);
    REQUIRE(shell.eval("set_coi false"));
    CHECK(shell.session().bmcOptions().enableCoi == false);
    REQUIRE(shell.eval("set_engine bmc"));
    REQUIRE(shell.eval("set_coi true"));
    CHECK_FALSE(shell.eval("set_engine bogus"));

    REQUIRE(shell.eval("select_property p_reset_when_low"));
    CHECK(shell.session().bmcOptions().property == "p_reset_when_low");
    REQUIRE(shell.eval("set_show_monitors true"));
    CHECK(shell.session().bmcOptions().showMonitors == true);
    REQUIRE(shell.eval("clear_property"));
    CHECK_FALSE(shell.session().bmcOptions().property.has_value());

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
    CHECK(shell.session().bmcOptions().depth == 12);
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
