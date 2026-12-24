// SPDX-License-Identifier: MIT
#include "rational.hpp"

#include <charconv>
#include <cmath>
#include <limits>
#include <numeric>
#include <system_error>

namespace formalrnm::ir {

namespace {

std::optional<int64_t> checkedMul64(int64_t a, int64_t b) {
    if (a == 0 || b == 0)
        return int64_t{0};
    constexpr int64_t kMin64 = std::numeric_limits<int64_t>::min();
    if (a == kMin64 || b == kMin64)
        return std::nullopt;
    bool neg = (a < 0) != (b < 0);
    uint64_t ua = static_cast<uint64_t>(a < 0 ? -a : a);
    uint64_t ub = static_cast<uint64_t>(b < 0 ? -b : b);
    constexpr uint64_t kMax64 = static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
    if (ua > kMax64 / ub)
        return std::nullopt;
    uint64_t prod = ua * ub;
    return neg ? -static_cast<int64_t>(prod) : static_cast<int64_t>(prod);
}

std::optional<int64_t> checkedAdd64(int64_t a, int64_t b) {
    constexpr int64_t kMax64 = std::numeric_limits<int64_t>::max();
    constexpr int64_t kSymMin = -kMax64;
    if (b > 0 && a > kMax64 - b)
        return std::nullopt;
    if (b < 0 && a < kSymMin - b)
        return std::nullopt;
    return a + b;
}

std::optional<SmallRat> makeSmallRat(int64_t num, int64_t den) {
    constexpr int64_t kMin64 = std::numeric_limits<int64_t>::min();
    if (den == 0 || num == kMin64 || den == kMin64)
        return std::nullopt;
    if (den < 0) {
        num = -num;
        den = -den;
    }
    if (num == 0)
        return SmallRat{0, 1};
    int64_t g = std::gcd(num < 0 ? -num : num, den);
    return SmallRat{num / g, den / g};
}

std::optional<int64_t> parseSignedInt64(std::string_view sv) {
    if (sv.empty())
        return std::nullopt;
    bool neg = false;
    size_t i = 0;
    if (sv[0] == '-') {
        neg = true;
        i = 1;
    } else if (sv[0] == '+') {
        i = 1;
    }
    if (i >= sv.size())
        return std::nullopt;
    uint64_t acc = 0;
    constexpr uint64_t kLimit = static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
    for (; i < sv.size(); ++i) {
        char c = sv[i];
        if (c < '0' || c > '9')
            return std::nullopt;
        uint64_t d = static_cast<uint64_t>(c - '0');
        if (acc > (kLimit - d) / 10)
            return std::nullopt;
        acc = acc * 10 + d;
    }
    return neg ? -static_cast<int64_t>(acc) : static_cast<int64_t>(acc);
}

} // namespace

std::optional<SmallRat> parseSmallReal(std::string_view text) {
    if (text.empty())
        return std::nullopt;

    if (auto slash = text.find('/'); slash != std::string_view::npos) {
        auto n = parseSignedInt64(text.substr(0, slash));
        auto d = parseSignedInt64(text.substr(slash + 1));
        if (!n || !d)
            return std::nullopt;
        return makeSmallRat(*n, *d);
    }

    size_t pos = 0;
    bool neg = false;
    if (text[0] == '-') {
        neg = true;
        pos = 1;
    } else if (text[0] == '+') {
        pos = 1;
    }
    if (pos >= text.size())
        return std::nullopt;

    size_t expPos = text.find_first_of("eE", pos);
    std::string_view mantissa = (expPos == std::string_view::npos) ? text.substr(pos)
                                                                   : text.substr(pos, expPos - pos);
    int64_t exp10 = 0;
    if (expPos != std::string_view::npos) {
        auto e = parseSignedInt64(text.substr(expPos + 1));
        if (!e || *e < -30 || *e > 30)
            return std::nullopt;
        exp10 = *e;
    }

    std::string digits;
    digits.reserve(mantissa.size());
    bool seenDot = false;
    bool anyDigit = false;
    int64_t fracCount = 0;
    for (char c : mantissa) {
        if (c == '.') {
            if (seenDot)
                return std::nullopt;
            seenDot = true;
            continue;
        }
        if (c < '0' || c > '9')
            return std::nullopt;
        anyDigit = true;
        if (!digits.empty() || c != '0')
            digits.push_back(c);
        if (seenDot)
            ++fracCount;
    }
    if (!anyDigit)
        return std::nullopt;
    if (digits.empty())
        return SmallRat{0, 1};

    exp10 -= fracCount;
    while (!digits.empty() && digits.back() == '0') {
        digits.pop_back();
        ++exp10;
    }

    auto mag = parseSignedInt64(digits);
    if (!mag)
        return std::nullopt;
    int64_t num = neg ? -*mag : *mag;
    int64_t den = 1;
    if (exp10 > 0) {
        if (exp10 > 18)
            return std::nullopt;
        for (int64_t i = 0; i < exp10; ++i) {
            auto next = checkedMul64(num, 10);
            if (!next)
                return std::nullopt;
            num = *next;
        }
    } else if (exp10 < 0) {
        if (-exp10 > 18)
            return std::nullopt;
        for (int64_t i = 0; i < -exp10; ++i) {
            auto next = checkedMul64(den, 10);
            if (!next)
                return std::nullopt;
            den = *next;
        }
    }
    return makeSmallRat(num, den);
}

std::string formatSmallRat(SmallRat r) {
    if (r.num == 0)
        return "0.0";
    if (r.den == 1)
        return std::to_string(r.num) + ".0";
    return std::to_string(r.num) + "/" + std::to_string(r.den);
}

std::optional<SmallRat> negSmallRat(SmallRat a) {
    return makeSmallRat(-a.num, a.den);
}

std::optional<SmallRat> addSmallRat(SmallRat a, SmallRat b) {
    int64_t g = std::gcd(a.den, b.den);
    auto t1 = checkedMul64(a.num, b.den / g);
    auto t2 = checkedMul64(b.num, a.den / g);
    if (!t1 || !t2)
        return std::nullopt;
    auto num = checkedAdd64(*t1, *t2);
    auto den = checkedMul64(a.den / g, b.den);
    if (!num || !den)
        return std::nullopt;
    return makeSmallRat(*num, *den);
}

std::optional<SmallRat> subSmallRat(SmallRat a, SmallRat b) {
    auto nb = negSmallRat(b);
    if (!nb)
        return std::nullopt;
    return addSmallRat(a, *nb);
}

std::optional<SmallRat> mulSmallRat(SmallRat a, SmallRat b) {
    if (a.num == 0 || b.num == 0)
        return SmallRat{0, 1};
    int64_t an = a.num < 0 ? -a.num : a.num;
    int64_t bn = b.num < 0 ? -b.num : b.num;
    int64_t g1 = std::gcd(an, b.den);
    int64_t g2 = std::gcd(bn, a.den);
    auto num = checkedMul64(a.num / g1, b.num / g2);
    auto den = checkedMul64(a.den / g2, b.den / g1);
    if (!num || !den)
        return std::nullopt;
    return makeSmallRat(*num, *den);
}

std::optional<SmallRat> divSmallRat(SmallRat a, SmallRat b) {
    if (b.num == 0)
        return std::nullopt;
    auto inv = makeSmallRat(b.den, b.num);
    if (!inv)
        return std::nullopt;
    return mulSmallRat(a, *inv);
}

std::optional<int> cmpSmallRat(SmallRat a, SmallRat b) {
    if (a.num == b.num && a.den == b.den)
        return 0;
    if (a.num <= 0 && b.num > 0)
        return -1;
    if (a.num >= 0 && b.num < 0)
        return 1;
    if (a.num < 0 && b.num == 0)
        return -1;
    if (a.num > 0 && b.num == 0)
        return 1;
    int64_t g = std::gcd(a.den, b.den);
    auto lhs = checkedMul64(a.num, b.den / g);
    auto rhs = checkedMul64(b.num, a.den / g);
    if (!lhs || !rhs)
        return std::nullopt;
    if (*lhs < *rhs)
        return -1;
    if (*lhs > *rhs)
        return 1;
    return 0;
}

std::optional<double> parseDouble(std::string_view text) {
    if (const auto slash = text.find('/'); slash != std::string_view::npos) {
        const auto num = parseDouble(text.substr(0, slash));
        const auto den = parseDouble(text.substr(slash + 1));
        if (!num || !den || *den == 0.0)
            return std::nullopt;
        return *num / *den;
    }
    double value = 0.0;
    const char* const end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || !std::isfinite(value))
        return std::nullopt;
    return value;
}

} // namespace formalrnm::ir
