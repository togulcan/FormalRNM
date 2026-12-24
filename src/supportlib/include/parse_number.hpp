// SPDX-License-Identifier: MIT
//
// Strict parsing of numbers typed by a user.
#pragma once

#include <concepts>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace formalrnm {

/// Reads all of `text` as a decimal number. Signs, blanks, and trailing characters are errors.
std::optional<uint64_t> parseDecimal(std::string_view text);

/// Reads all of `text` as a decimal number between `min` and `max`.
template <std::unsigned_integral T>
std::optional<T> parseUint(std::string_view text, T min = 0,
                           T max = std::numeric_limits<T>::max()) {
    const auto value = parseDecimal(text);
    if (!value || *value < min || *value > max)
        return std::nullopt;
    return static_cast<T>(*value);
}

} // namespace formalrnm
