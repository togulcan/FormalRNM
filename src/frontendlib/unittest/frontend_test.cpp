// SPDX-License-Identifier: MIT
// Unit tests for the slang-based SystemVerilog frontend.

#include "frontend.hpp"
#include "frontend_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/ParameterSymbols.h>

#include <filesystem>
#include <fstream>

using namespace formalrnm;
using namespace formalrnm::test;

TEST_CASE("frontend elaborates all example benchmarks cleanly", "[frontend][examples]") {
    const std::vector<std::pair<std::string, std::string>> examples = {
        {FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv", "uvlo_monitor"},
        {FORMALRNM_EXAMPLES_DIR "/dac_ramp_checker.sv", "dac_ramp_checker"},
        {FORMALRNM_EXAMPLES_DIR "/ldo_regulator.sv", "ldo_regulator"},
        {FORMALRNM_EXAMPLES_DIR "/window_supervisor.sv", "window_supervisor"},
        {FORMALRNM_EXAMPLES_DIR "/hierarchical_pmic.sv", "hierarchical_pmic"},
    };

    for (const auto& [path, expectedTop] : examples) {
        DYNAMIC_SECTION("example: " << expectedTop) {
            auto res = elaborate({.files = {path}});
            INFO("Diagnostics:\n" << res.diagnostics);
            REQUIRE(res.ok());
            CHECK(res.design->top().name == expectedTop);
        }
    }
}

TEST_CASE("frontend always defines -DFORMAL", "[frontend]") {
    const std::string sv = R"(
        module m(input logic a, output logic y);
        `ifdef FORMAL
          assign y = a;
        `else
          this_is_a_syntax_error_if_formal_not_defined;
        `endif
        endmodule
    )";
    auto design = elaborateInline(sv);
    CHECK(design->top().name == "m");
}

TEST_CASE("frontend forwards custom -D defines", "[frontend]") {
    const std::string sv = R"(
        module m(input logic a, output logic y);
        `ifdef MY_WIDTH_FLAG
          assign y = a;
        `else
          syntax_error_missing_define;
        `endif
        endmodule
    )";
    auto design = elaborateInline(sv, {.defines = {"MY_WIDTH_FLAG=1"}});
    CHECK(design->top().name == "m");
}

TEST_CASE("frontend overrides top-level parameters with -G", "[frontend]") {
    auto res = elaborate({
        .files = {FORMALRNM_EXAMPLES_DIR "/uvlo_monitor.sv"},
        .params = {{"V_OFFSET", "0.05"}},
        .top = "uvlo_monitor",
    });
    INFO("Diagnostics:\n" << res.diagnostics);
    REQUIRE(res.ok());

    const auto* sym = res.design->top().body.find("V_OFFSET");
    REQUIRE(sym != nullptr);
    REQUIRE(sym->kind == slang::ast::SymbolKind::Parameter);
    const auto& val = sym->as<slang::ast::ParameterSymbol>().getValue();
    REQUIRE(val.isReal());
    CHECK(static_cast<double>(val.real()) == 0.05);
}

TEST_CASE("frontend forwards -I include directories", "[frontend]") {
    auto incDir = std::filesystem::temp_directory_path() / "formalrnm_inc_test";
    std::filesystem::create_directories(incDir);
    auto hdrPath = incDir / "params.svh";
    {
        std::ofstream os(hdrPath);
        os << "localparam real V_TEST = 1.25;\n";
    }

    const std::string sv = R"(
        module m(input real vin, output logic ok);
          `include "params.svh"
          assign ok = (vin > V_TEST);
        endmodule
    )";

    auto design = elaborateInline(sv, {.includeDirs = {incDir.string()}});
    CHECK(design->top().name == "m");

    std::error_code ec;
    std::filesystem::remove_all(incDir, ec);
}

TEST_CASE("frontend selects top module with --top when multiple tops exist", "[frontend]") {
    const std::string sv = R"(
        module a(input logic x, output logic y); assign y = x; endmodule
        module b(input logic x, output logic y); assign y = !x; endmodule
    )";

    TempSvFile tmp(sv);

    // Without --top, elaboration must reject ambiguous multiple tops.
    auto ambiguous = elaborate({.files = {tmp.str()}});
    CHECK_FALSE(ambiguous.ok());
    CHECK(ambiguous.diagnostics.find("top-level") != std::string::npos);

    // With --top b, elaboration succeeds and picks `b`.
    auto selected = elaborate({.files = {tmp.str()}, .top = "b"});
    INFO("Diagnostics:\n" << selected.diagnostics);
    REQUIRE(selected.ok());
    CHECK(selected.design->top().name == "b");
}

TEST_CASE("frontend reports errors cleanly on invalid inputs", "[frontend]") {
    SECTION("empty file list") {
        auto res = elaborate({});
        CHECK_FALSE(res.ok());
        CHECK_FALSE(res.diagnostics.empty());
    }

    SECTION("nonexistent file") {
        auto res = elaborate({.files = {"/nonexistent/path/does_not_exist.sv"}});
        CHECK_FALSE(res.ok());
        CHECK_FALSE(res.diagnostics.empty());
    }

    SECTION("syntax error in SystemVerilog") {
        TempSvFile bad("module broken(input logic a; assign a = ; endmodule");
        auto res = elaborate({.files = {bad.str()}});
        CHECK_FALSE(res.ok());
        CHECK_FALSE(res.diagnostics.empty());
    }
}
