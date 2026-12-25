// SPDX-License-Identifier: MIT
#include "trace.hpp"

#include <algorithm>
#include <cstdio>
#include <string_view>

namespace formalrnm {

namespace {

constexpr int kMaxDecimals = 12;

bool isDigits(std::string_view s) {
    return !s.empty() &&
           std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

/// The exact decimal expansion of `num / den`, if it has at most kMaxDecimals decimals.
std::optional<std::string> exactDecimal(std::string_view num, std::string_view den) {
    // A fraction in lowest terms with that few decimals has a denominator of at most
    // 10^kMaxDecimals, so the remainders below fit into 64 bits however long `num` is.
    if (den.size() > kMaxDecimals + 1)
        return std::nullopt;
    uint64_t d = 0;
    for (char c : den)
        d = d * 10 + static_cast<uint64_t>(c - '0');
    if (d == 0)
        return std::nullopt;

    std::string out;
    uint64_t rem = 0;
    for (char c : num) {
        rem = rem * 10 + static_cast<uint64_t>(c - '0');
        if (const uint64_t q = rem / d; q != 0 || !out.empty())
            out.push_back(static_cast<char>('0' + q));
        rem %= d;
    }
    if (out.empty())
        out = "0";
    if (rem != 0)
        out.push_back('.');
    for (int i = 0; i < kMaxDecimals && rem != 0; ++i) {
        rem *= 10;
        out.push_back(static_cast<char>('0' + rem / d));
        rem %= d;
    }
    if (rem != 0)
        return std::nullopt;
    return out;
}

} // namespace

std::string TraceValue::str() const {
    if (unknown)
        return "?";
    if (!isReal())
        return std::to_string(bits.size()) + "'b" + bits;

    char buf[32];
    if (isIrrational()) {
        std::snprintf(buf, sizeof(buf), "~%.6g (irrational)", approx);
        return buf;
    }
    std::string_view text = rational;
    const bool negative = text.starts_with('-');
    if (negative)
        text.remove_prefix(1);
    const size_t slash = text.find('/');
    if (slash == std::string_view::npos || !isDigits(text.substr(0, slash)) ||
        !isDigits(text.substr(slash + 1)))
        return rational; // an integer, or already a decimal
    if (auto dec = exactDecimal(text.substr(0, slash), text.substr(slash + 1)))
        return (negative ? "-" : "") + *dec;
    std::snprintf(buf, sizeof(buf), " (~%.6g)", approx);
    return rational + buf;
}

} // namespace formalrnm
