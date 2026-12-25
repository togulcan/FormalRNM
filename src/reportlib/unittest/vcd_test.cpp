// SPDX-License-Identifier: MIT
// Unit tests for the mixed-signal VCD (Value Change Dump) writer.

#include "vcd.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <filesystem>
#include <fstream>
#include <set>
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

TEST_CASE("writeVcd marks unknown BV as x, omits unknown Real, and emits $comment warning",
          "[vcd]") {
    auto ts = makeSampleTs();
    Counterexample cex;
    cex.failCycle = 0;
    cex.hasUnknownSignals = true;
    cex.warning = "COI counterexample reconstruction failed; pruned signals marked '?'";
    cex.cycles = {
        {.cycle = 0,
         .values = {TraceValue::unknownBV(1), TraceValue::unknownBV(4), TraceValue::unknownReal(),
                    TraceValue::bv("0")}},
    };

    std::ostringstream os;
    writeVcd(os, ts, cex, /*includeMonitors=*/false);
    const std::string out = os.str();

    CHECK(out.find("$comment COI counterexample reconstruction failed") != std::string::npos);
    CHECK(out.find("x!\n") != std::string::npos);
    CHECK(out.find("bxxxx \"\n") != std::string::npos);
    // Unknown real must NOT fabricate r0 or rnan.
    CHECK(out.find("r0 ") == std::string::npos);
    CHECK(out.find("rnan ") == std::string::npos);
}

TEST_CASE("writeVcd writes irrational numbers as decimals", "[vcd]") {
    const auto ts = makeSampleTs();
    Counterexample cex;
    cex.failCycle = 1;
    for (const double sign : {1.0, -1.0}) {
        const auto root = TraceValue::real(
            std::string("(root-obj (+ (^ x 2) (- 2)) ") + (sign > 0 ? "2)" : "1)"),
            sign * 1.4142135623730951);
        cex.cycles.push_back({.cycle = static_cast<uint32_t>(cex.cycles.size()),
                              .values = {TraceValue::bv("1"), TraceValue::bv("0011"), root,
                                         TraceValue::bv("0")}});
    }
    std::ostringstream os;
    writeVcd(os, ts, cex, /*includeMonitors=*/false);
    const std::string out = os.str();
    CHECK(out.find("r1.414213562373095 ") != std::string::npos);
    CHECK(out.find("r-1.414213562373095 ") != std::string::npos);
    CHECK(out.find("root-obj") == std::string::npos);
}

TEST_CASE("VcdWriter stress: 200+ signals unique IDs, deep hierarchy scopes, wide 128-bit BV, and delta compression",
          "[vcd][stress]") {
    TransitionSystem ts;
    ts.top = "vcd_stress_top";

    constexpr size_t kNumSigs = 210; // Forces multi-character base-94 VCD IDs (> 94)
    for (size_t i = 0; i < kNumSigs; ++i) {
        std::string name = "u_grp" + std::to_string(i / 50) + ".u_leaf" + std::to_string(i % 10) +
                           ".sig_" + std::to_string(i);
        Sort s = (i == 0) ? Sort::bv(128) : ((i % 3 == 0) ? Sort::real() : Sort::bv(4));
        ts.addSignal({.name = name, .sort = s, .kind = SignalKind::Input});
    }

    Counterexample cex;
    cex.failCycle = 2;
    for (uint32_t c = 0; c <= 2; ++c) {
        TraceCycle row;
        row.cycle = c;
        row.values.reserve(kNumSigs);
        for (size_t i = 0; i < kNumSigs; ++i) {
            if (i == 0) {
                std::string bits128(128, (c == 2) ? '1' : '0');
                row.values.push_back(TraceValue::bv(bits128));
            } else if (i % 3 == 0) {
                // Only signal 3 changes across cycles; others stay constant (delta compressed).
                double v = (i == 3) ? (1.25 * static_cast<double>(c)) : 2.5;
                row.values.push_back(TraceValue::real(std::to_string(v), v));
            } else {
                row.values.push_back(TraceValue::bv("0101"));
            }
        }
        cex.cycles.push_back(std::move(row));
    }

    std::ostringstream os;
    writeVcd(os, ts, cex, /*includeMonitors=*/false);
    const std::string out = os.str();

    // Parse all `$var` declarations: verify 210 unique printable ASCII (33..126) IDs and balanced scopes.
    std::istringstream is(out);
    std::string line;
    std::set<std::string> ids;
    int scopeDepth = 0;
    size_t cycle1Changes = 0;
    bool inCycle1 = false;
    while (std::getline(is, line)) {
        if (line.starts_with("$scope "))
            ++scopeDepth;
        else if (line.starts_with("$upscope "))
            --scopeDepth;
        else if (line.starts_with("$var ")) {
            std::istringstream ls(line);
            std::string kw, ty, width, id;
            ls >> kw >> ty >> width >> id;
            REQUIRE_FALSE(id.empty());
            for (unsigned char ch : id) {
                CHECK(ch >= 33);
                CHECK(ch <= 126);
            }
            CHECK(ids.insert(id).second);
        } else if (line == "#1") {
            inCycle1 = true;
        } else if (line == "#2") {
            inCycle1 = false;
        } else if (inCycle1 && !line.empty()) {
            ++cycle1Changes;
        }
    }

    CHECK(scopeDepth == 0);
    CHECK(ids.size() == kNumSigs);
    // At cycle 1, ONLY signal 3 changed — all other 209 unchanged signals were delta-compressed!
    CHECK(cycle1Changes == 1);
    // 128-bit wide BV change at cycle 2 emitted cleanly.
    CHECK(out.find("b" + std::string(128, '1') + " !") != std::string::npos);
}

TEST_CASE("writeVcd gives the global clock one active edge at the end of each cycle", "[vcd]") {
    TransitionSystem ts;
    ts.top = "clk_dut";
    const bool posedge = GENERATE(true, false);
    const auto edge = posedge ? ClockEdge::Pos : ClockEdge::Neg;
    ts.addSignal({.name = "clk", .sort = Sort::boolean(), .clockEdge = edge});
    ts.addSignal({.name = "q", .sort = Sort::boolean(), .kind = SignalKind::State});
    ts.addSignal({.name = "u.clk", .sort = Sort::boolean(), .kind = SignalKind::Wire,
                  .clockEdge = edge});

    // The solver's values of the clock are arbitrary and must not show up.
    Counterexample cex;
    cex.failCycle = 1;
    cex.cycles = {
        {.cycle = 0, .values = {TraceValue::bv("1"), TraceValue::bv("0"), TraceValue::bv("1")}},
        {.cycle = 1, .values = {TraceValue::bv("1"), TraceValue::bv("1"), TraceValue::bv("1")}},
    };
    std::ostringstream os;
    writeVcd(os, ts, cex);
    const std::string out = os.str();
    const std::string marker = "$enddefinitions $end\n";
    const std::string changes = out.substr(out.find(marker) + marker.size());
    CHECK(changes == (posedge ? "#0\n0!\n0#\n0\"\n"
                                "#10\n1!\n1#\n1\"\n"
                                "#15\n0!\n0#\n"
                                "#20\n1!\n1#\n"
                              : "#0\n1!\n1#\n0\"\n"
                                "#10\n0!\n0#\n1\"\n"
                                "#15\n1!\n1#\n"
                                "#20\n0!\n0#\n"));
}
