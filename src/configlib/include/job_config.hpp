// SPDX-License-Identifier: MIT
//
// Declarative TOML verification job configuration and loader.
#pragma once

#include "check_options.hpp"
#include "convert.hpp"
#include "frontend.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace formalrnm {

/// Declarative verification job specification (loaded from `.toml` or CLI).
struct JobConfig {
    FrontendOptions frontend;
    ConvertOptions convert;
    CheckOptions check;
    std::optional<std::string> vcdPath;
    bool dumpIr = false;
};

/// Parses and loads declarative TOML verification job configurations.
class JobConfigLoader {
public:
    /// Parses a TOML job config string, resolving relative paths against `baseDir`.
    /// Throws `std::runtime_error` on syntax or schema errors.
    static JobConfig parseToml(std::string_view tomlText,
                               const std::filesystem::path& baseDir = {});

    /// Loads a TOML job config file from disk, resolving relative paths against
    /// the file's parent directory. Throws `std::runtime_error` on I/O or schema errors.
    static JobConfig loadFile(const std::string& path);
};

/// Parses a declarative TOML job configuration from text.
JobConfig parseJobToml(std::string_view tomlText, const std::filesystem::path& baseDir = {});

/// Loads a declarative TOML job file from disk.
JobConfig loadJobFile(const std::string& path);

} // namespace formalrnm
