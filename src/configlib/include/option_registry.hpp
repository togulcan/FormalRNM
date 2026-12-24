// SPDX-License-Identifier: MIT
//
// Registry of all scalar job options. The command line, TOML job files, Session, the Tcl shell, and
// Python all take names, limits, and descriptions from here: a new option needs a member in
// ConvertOptions or CheckOptions, and one entry in the table.
#pragma once

#include "job_config.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace formalrnm {

struct OptionSpec {
    /// The member that holds the value.
    using Field = std::variant<bool ConvertOptions::*, uint32_t ConvertOptions::*,
                               bool CheckOptions::*, uint32_t CheckOptions::*,
                               uint64_t CheckOptions::*, Engine CheckOptions::*>;

    std::string_view name;        ///< Canonical option name (e.g. "depth", "timeout_ms").
    std::string_view tclCommand;  ///< Tcl setter (e.g. "set_depth", "set_timeout").
    std::string_view tclAlias;    ///< Optional extra Tcl alias (e.g. "set_timeout_ms"), or "".
    std::string_view valueSyntax; ///< Usage placeholder (e.g. "<N>", "<bool>", "<ms>").
    std::string_view description;
    Field field;
    uint64_t min = 0; ///< Limits of a number.
    uint64_t max = UINT64_MAX;

    bool isBool() const;
    bool isNumber() const;

    /// True for an option of the conversion from SystemVerilog to IR, and false for one of the
    /// verification. A change of the former makes the converted design obsolete.
    bool affectsConversion() const;

    std::string get(const JobConfig& job) const;

    /// Parses `text` and stores the value. Throws `std::invalid_argument`, naming the option as
    /// `label` (by default `name`), if the text is no valid value.
    void set(JobConfig& job, std::string_view text, std::string_view label = {}) const;
};

/// All options, in the order in which they are documented.
const std::vector<OptionSpec>& optionSpecs();

/// Finds an option by its canonical name, or returns nullptr.
const OptionSpec* findOption(std::string_view name);

/// Like `findOption`, but throws `std::invalid_argument` for an unknown name.
const OptionSpec& requireOption(std::string_view name);

} // namespace formalrnm
