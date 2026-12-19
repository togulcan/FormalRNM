// SPDX-License-Identifier: MIT
// Shared helpers for FormalRNM unit and regression tests.
#pragma once

#include "formalrnm/bmc.hpp"
#include "formalrnm/frontend.hpp"
#include "formalrnm/ir.hpp"
#include "formalrnm/lower.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>

namespace formalrnm::test {

/// RAII temporary SystemVerilog file for inline unit tests.
struct TempSvFile {
    std::filesystem::path path;

    explicit TempSvFile(const std::string& content, const std::string& prefix = "formalrnm_test") {
        static std::atomic<uint64_t> counter{0};
        auto dir = std::filesystem::temp_directory_path() / "formalrnm_tests";
        std::filesystem::create_directories(dir);
        path = dir / (prefix + "_" + std::to_string(++counter) + ".sv");
        std::ofstream os(path);
        REQUIRE(os.good());
        os << content;
    }

    ~TempSvFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }

    TempSvFile(const TempSvFile&) = delete;
    TempSvFile& operator=(const TempSvFile&) = delete;

    std::string str() const { return path.string(); }
};

/// Elaborates an inline SystemVerilog snippet and requires success.
inline std::unique_ptr<Design> elaborateInline(const std::string& sv,
                                               FrontendOptions opts = {}) {
    TempSvFile tmp(sv);
    opts.files.push_back(tmp.str());
    auto res = elaborate(opts);
    INFO("Diagnostics:\n" << res.diagnostics);
    REQUIRE(res.ok());
    return std::move(res.design);
}

/// Elaborates and lowers an inline SystemVerilog snippet.
inline ir::TransitionSystem lowerInline(const std::string& sv, FrontendOptions opts = {}) {
    auto design = elaborateInline(sv, std::move(opts));
    return lower(*design);
}

/// Finds a property result by name inside a BmcReport.
inline const PropertyResult* findResult(const BmcReport& report, const std::string& name) {
    for (const auto& r : report.results) {
        if (r.name == name)
            return &r;
    }
    return nullptr;
}

/// Finds a property by name inside a TransitionSystem.
inline const ir::Property* findProperty(const ir::TransitionSystem& ts, const std::string& name) {
    for (const auto& p : ts.properties) {
        if (p.name == name)
            return &p;
    }
    return nullptr;
}

} // namespace formalrnm::test
