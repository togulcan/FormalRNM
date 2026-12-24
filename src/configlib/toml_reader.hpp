// SPDX-License-Identifier: MIT
// Checked access to one section of a TOML job file.
#pragma once

#include "option_registry.hpp"

#include <toml++/toml.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace formalrnm {

/// Every getter returns nothing for a missing key, and throws `std::runtime_error` for a value of
/// the wrong type.
class TomlSection {
public:
    /// The table `name` of `root`, or nothing if `root` has none.
    static std::optional<TomlSection> find(const toml::table& root, std::string_view name);

    bool has(std::string_view key) const { return table_.contains(key); }

    std::optional<bool> boolean(std::string_view key) const;
    std::optional<std::string> nonEmptyString(std::string_view key) const;
    std::vector<std::string> strings(std::string_view key) const;

    /// Text of each entry of the table `key`: strings, integers, or finite reals.
    std::vector<std::pair<std::string, std::string>> parameters(std::string_view key) const;

    /// Copies the registered options for which this section has a key.
    void readOptions(const std::vector<const OptionSpec*>& specs, JobConfig& job) const;

    /// Throws for a key that is neither in `keys` nor the name of one of `specs`.
    void rejectUnknownKeys(const std::vector<std::string_view>& keys,
                           const std::vector<const OptionSpec*>& specs = {}) const;

    /// 'section.key', for messages.
    std::string label(std::string_view key) const;

private:
    TomlSection(const toml::table& table, std::string_view name) : table_(table), name_(name) {}

    std::string optionText(const OptionSpec& spec, const toml::node& node) const;

    const toml::table& table_;
    std::string name_;
};

} // namespace formalrnm
