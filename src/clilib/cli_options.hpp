// SPDX-License-Identifier: MIT
// Table of all command-line options: names, help, the commands that accept them, and their effect.
#pragma once

#include "cli_command.hpp"

#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace formalrnm {

struct CliOption {
    std::vector<std::string_view> names;
    std::string_view usage; ///< Names and value as shown in the help.
    std::string_view help;
    std::vector<CliCommand::Kind> commands; ///< The commands that accept the option.
    bool takesValue = false;
    bool joinsValue = false; ///< `-DNAME` is the same as `-D NAME`.

    /// Stores the effect in `cmd`. Throws `std::runtime_error` for an invalid value.
    std::function<void(CliCommand& cmd, const std::string& value)> apply;

    bool acceptedBy(CliCommand::Kind kind) const;
};

/// All options in the order of the help.
const std::vector<CliOption>& cliOptions();

/// An option as it was typed, possibly with its value joined to it.
struct CliOptionMatch {
    const CliOption* option = nullptr; ///< Null if there is no such option.
    std::string_view joinedValue;
};

CliOptionMatch matchCliOption(std::string_view arg);

} // namespace formalrnm
