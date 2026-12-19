// SPDX-License-Identifier: MIT
// Unit tests for the mixed-signal VCD (Value Change Dump) writer.

#include "vcd.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>

using namespace formalrnm;
using namespace formalrnm::ir;

namespace {

TransitionSystem makeSampleTs() {
    TransitionSystem ts;
    ts.top = "vcd_dut";
    ts.addSignal({.name = "rst_n", .sort = Sort::boolean(), .kind = SignalKind::Input, .isTopPort = true});
    ts.addSignal({.name = "code", .sort = Sort::bv(4), .kind = SignalKind::State, .isTopPort = true});
    ts.addSignal({.name = "vdd", .sort = Sort::real(), .kind = SignalKind::Input, .isTopPort = true});
    ts.addSignal({.name = "__mon_past", .sort = Sort::boolean(), .kind = SignalKind::State, .isMonitor = true});
    return ts;
}

Counterexample makeSampleCex() {
    Counterexample cex;
    cex.failCycle = 1;
    cex.cycles = {
        {.cycle = 0,
         .values = {TraceValue::bv("1"), TraceValue::bv("0000"), TraceValue::real("2.50", 2.50),
                    TraceValue::bv("0")}},
        {.cycle = 1,
         .values = {TraceValue::bv("1"), TraceValue::bv("1010"), TraceValue::real("2.42", 2.42),
                    TraceValue::bv("1")}},
    };
    return cex;
}

} // namespace

TEST_CASE("writeVcd emits valid IEEE 1364 header, declarations, and mixed-signal values", "[vcd]") {
    auto ts = makeSampleTs();
    auto cex = makeSampleCex();

    std::ostringstream os;
    writeVcd(os, ts, cex, /*includeMonitors=*/false);
    const std::string out = os.str();

    CHECK(out.find("$timescale") != std::string::npos);
    CHECK(out.find("$scope module vcd_dut $end") != std::string::npos);
    CHECK(out.find("$var reg 1") != std::string::npos);
    CHECK(out.find("rst_n $end") != std::string::npos);
    CHECK(out.find("$var reg 4") != std::string::npos);
    CHECK(out.find("code $end") != std::string::npos);
    CHECK(out.find("$var real 64") != std::string::npos);
    CHECK(out.find("vdd $end") != std::string::npos);
    CHECK(out.find("$upscope $end") != std::string::npos);
    CHECK(out.find("$enddefinitions $end") != std::string::npos);

    // Cycle timestamps and mixed-signal value formats
    CHECK(out.find("#0") != std::string::npos);
    CHECK(out.find("#1") != std::string::npos);
    CHECK(out.find("b1010 ") != std::string::npos);
    CHECK(out.find("r2.42 ") != std::string::npos);

    // Monitor signal excluded by default
    CHECK(out.find("__mon_past") == std::string::npos);
}

TEST_CASE("writeVcd includes monitor signals when requested", "[vcd]") {
    auto ts = makeSampleTs();
    auto cex = makeSampleCex();

    std::ostringstream os;
    writeVcd(os, ts, cex, /*includeMonitors=*/true);
    CHECK(os.str().find("__mon_past") != std::string::npos);

    // Direct VcdWriter usage matches free-function wrapper.
    std::ostringstream os2;
    VcdWriter(ts, /*includeMonitors=*/true).write(os2, cex);
    CHECK(os2.str() == os.str());
}

TEST_CASE("writeVcdFile writes to disk and throws on invalid path", "[vcd]") {
    auto ts = makeSampleTs();
    auto cex = makeSampleCex();

    auto outPath = std::filesystem::temp_directory_path() / "formalrnm_vcd_test.vcd";
    std::error_code ec;
    std::filesystem::remove(outPath, ec);

    REQUIRE_NOTHROW(writeVcdFile(outPath.string(), ts, cex));
    REQUIRE(std::filesystem::exists(outPath));

    std::ifstream is(outPath);
    std::string contents((std::istreambuf_iterator<char>(is)), std::istreambuf_iterator<char>());
    CHECK(contents.find("$enddefinitions $end") != std::string::npos);

    std::filesystem::remove(outPath, ec);

    CHECK_THROWS(writeVcdFile("/nonexistent_dir_formalrnm/out.vcd", ts, cex));
}
