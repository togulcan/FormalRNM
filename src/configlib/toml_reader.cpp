// SPDX-License-Identifier: MIT
#include "toml_reader.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace formalrnm {

namespace {

/// Shortest text that reads back as the same number, and as a real literal: an untyped parameter
/// takes the type of its override, so `2.0` must not turn into the integer `2`.
std::string formatReal(double value, const std::string& label) {
    if (!std::isfinite(value))
        throw std::runtime_error("parameters in " + label + " must be finite");
    std::array<char, 64> buf{};
    const auto res = std::to_chars(buf.data(), buf.data() + buf.size(), value);
    std::string text(buf.data(), res.ptr);
    if (text.find_first_of(".e") == std::string::npos)
        text += ".0";
    return text;
}

} // namespace

std::optional<TomlSection> TomlSection::find(const toml::table& root, std::string_view name) {
    const auto* node = root.get(name);
    if (!node)
        return std::nullopt;
    const auto* table = node->as_table();
    if (!table)
        throw std::runtime_error("'" + std::string(name) + "' must be a table");
    return TomlSection(*table, name);
}

std::string TomlSection::label(std::string_view key) const {
    return "'" + name_ + "." + std::string(key) + "'";
}

std::optional<bool> TomlSection::boolean(std::string_view key) const {
    const auto* node = table_.get(key);
    if (!node)
        return std::nullopt;
    const auto* value = node->as_boolean();
    if (!value)
        throw std::runtime_error(label(key) + " must be a boolean");
    return value->get();
}

std::optional<std::string> TomlSection::nonEmptyString(std::string_view key) const {
    const auto* node = table_.get(key);
    if (!node)
        return std::nullopt;
    auto value = node->value<std::string>();
    if (!value || value->empty())
        throw std::runtime_error(label(key) + " must be a non-empty string");
    return value;
}

std::vector<std::string> TomlSection::strings(std::string_view key) const {
    std::vector<std::string> out;
    const auto* node = table_.get(key);
    if (!node)
        return out;
    const auto* array = node->as_array();
    if (!array)
        throw std::runtime_error(label(key) + " must be an array of strings");
    for (const auto& element : *array) {
        auto value = element.value<std::string>();
        if (!value)
            throw std::runtime_error("every entry in " + label(key) + " must be a string");
        out.push_back(std::move(*value));
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> TomlSection::parameters(
    std::string_view key) const {
    std::vector<std::pair<std::string, std::string>> out;
    const auto* node = table_.get(key);
    if (!node)
        return out;
    const auto* table = node->as_table();
    if (!table)
        throw std::runtime_error(label(key) + " must be a table of parameter overrides");
    for (const auto& [k, value] : *table) {
        std::string text;
        if (auto s = value.value<std::string>())
            text = *s;
        else if (const auto* i = value.as_integer())
            text = std::to_string(i->get());
        else if (const auto* d = value.as_floating_point())
            text = formatReal(d->get(), label(key));
        else
            throw std::runtime_error("parameter '" + std::string(k.str()) + "' in " + label(key) +
                                     " must be a string, int, or float");
        out.emplace_back(k.str(), std::move(text));
    }
    return out;
}

std::string TomlSection::optionText(const OptionSpec& spec, const toml::node& node) const {
    if (spec.isBool()) {
        if (const auto* value = node.as_boolean())
            return value->get() ? "1" : "0";
        throw std::runtime_error(label(spec.name) + " must be a boolean");
    }
    if (spec.isNumber()) {
        if (const auto value = node.value<int64_t>())
            return std::to_string(*value);
        throw std::runtime_error(label(spec.name) + " must be an integer");
    }
    if (const auto value = node.value<std::string>())
        return *value;
    throw std::runtime_error(label(spec.name) + " must be a string");
}

void TomlSection::readOptions(const std::vector<const OptionSpec*>& specs, JobConfig& job) const {
    for (const auto* spec : specs) {
        const auto* node = table_.get(spec->name);
        if (!node)
            continue;
        const std::string text = optionText(*spec, *node);
        try {
            spec->set(job, text, name_ + "." + std::string(spec->name));
        } catch (const std::invalid_argument& ex) {
            throw std::runtime_error(ex.what());
        }
    }
}

void TomlSection::rejectUnknownKeys(const std::vector<std::string_view>& keys,
                                    const std::vector<const OptionSpec*>& specs) const {
    for (const auto& [k, _] : table_) {
        const std::string_view key = k.str();
        if (std::ranges::find(keys, key) == keys.end() &&
            std::ranges::find(specs, key, &OptionSpec::name) == specs.end()) {
            throw std::runtime_error("unknown key '" + std::string(key) + "' in [" + name_ + "]");
        }
    }
}

} // namespace formalrnm
