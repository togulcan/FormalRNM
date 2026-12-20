// SPDX-License-Identifier: MIT
// Shared helpers for frontendlib unit tests.
#pragma once

#include "frontend.hpp"
#include "convert.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

namespace formalrnm::test {

/// RAII temporary SystemVerilog file for inline unit tests.
struct TempSvFile {
    std::filesystem::path path;

    explicit TempSvFile(const std::string& content, const std::string& prefix = "formalrnm_test") {
        static const uint64_t procToken = []() {
            std::random_device rd;
            return (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
        }();
        static std::atomic<uint64_t> counter{0};
        auto dir = std::filesystem::temp_directory_path() / "formalrnm_tests";
        std::filesystem::create_directories(dir);
        path = dir / (prefix + "_" + std::to_string(procToken) + "_" +
                      std::to_string(++counter) + ".sv");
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

/// Elaborates and converts an inline SystemVerilog snippet.
inline ir::TransitionSystem convertInline(const std::string& sv, FrontendOptions opts = {},
                                          ConvertOptions convOpts = {}) {
    auto design = elaborateInline(sv, std::move(opts));
    return convert(*design, convOpts);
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
