// SPDX-License-Identifier: MIT
#include "real_literal.hpp"

#include "convert.hpp"

#include <charconv>
#include <cmath>
#include <system_error>

namespace formalrnm::frontend {

std::string exactRealText(double v) {
    if (!std::isfinite(v))
        throw ConvertError("non-finite floating-point constant is not supported");
    if (v == 0.0)
        return "0.0";

    char buf[64];
    // slang only provides the double nearest to a literal. A multiple of 2^-20 was almost certainly
    // written exactly, so keep all of its digits; anything else (such as 0.1) stands for the
    // shortest decimal that rounds to this double.
    if (std::abs(v) < 0x1p32 && std::trunc(v * 0x1p20) == v * 0x1p20) {
        auto [end, err] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, 20);
        if (err != std::errc{})
            throw ConvertError("failed to format floating-point constant");
        std::string exact(buf, end);
        exact.erase(exact.find_last_not_of('0') + 1);
        return exact.back() == '.' ? exact + "0" : exact;
    }
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v);
    if (ec != std::errc{})
        throw ConvertError("failed to format floating-point constant");

    std::string s(buf, ptr);
    // Expand scientific notation (e.g. "1.5e-05" or "-2e+06") to exact decimal.
    auto ePos = s.find_first_of("eE");
    if (ePos == std::string::npos)
        return s;

    bool neg = false;
    size_t start = 0;
    if (s[0] == '-') {
        neg = true;
        start = 1;
    } else if (s[0] == '+') {
        start = 1;
    }

    std::string mant = s.substr(start, ePos - start);
    int exp = std::stoi(s.substr(ePos + 1));

    auto dotPos = mant.find('.');
    int fracDigits = 0;
    std::string digits;
    if (dotPos != std::string::npos) {
        fracDigits = static_cast<int>(mant.size() - dotPos - 1);
        digits = mant.substr(0, dotPos) + mant.substr(dotPos + 1);
    } else {
        digits = mant;
    }

    int decPos = static_cast<int>(digits.size()) - fracDigits + exp;
    std::string out = neg ? "-" : "";
    if (decPos <= 0) {
        out += "0.";
        out.append(static_cast<size_t>(-decPos), '0');
        out += digits;
    } else if (decPos >= static_cast<int>(digits.size())) {
        out += digits;
        out.append(static_cast<size_t>(decPos - static_cast<int>(digits.size())), '0');
    } else {
        out += digits.substr(0, static_cast<size_t>(decPos));
        out.push_back('.');
        out += digits.substr(static_cast<size_t>(decPos));
    }
    return out;
}

} // namespace formalrnm::frontend
