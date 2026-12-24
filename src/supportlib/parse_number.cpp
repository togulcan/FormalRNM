// SPDX-License-Identifier: MIT
#include "parse_number.hpp"

#include <charconv>

namespace formalrnm {

std::optional<uint64_t> parseDecimal(std::string_view text) {
    uint64_t value = 0;
    const char* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end)
        return std::nullopt;
    return value;
}

} // namespace formalrnm
