// SPDX-License-Identifier: MIT
//
// Exact rational arithmetic on small numbers. Every operation reports overflow as nullopt, so a
// caller either gets the exact result or leaves the expression to the solver.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace formalrnm::ir {

/// Overflow-safe exact 64-bit reduced rational (`den > 0`, `gcd(|num|, den) == 1`).
struct SmallRat {
    int64_t num = 0;
    int64_t den = 1;
};

std::optional<SmallRat> parseSmallReal(std::string_view text);
std::string formatSmallRat(SmallRat r);
std::optional<SmallRat> negSmallRat(SmallRat a);
std::optional<SmallRat> addSmallRat(SmallRat a, SmallRat b);
std::optional<SmallRat> subSmallRat(SmallRat a, SmallRat b);
std::optional<SmallRat> mulSmallRat(SmallRat a, SmallRat b);
std::optional<SmallRat> divSmallRat(SmallRat a, SmallRat b);
std::optional<int> cmpSmallRat(SmallRat a, SmallRat b);

/// The 64-bit floating-point number for a decimal or a fraction (`1/3`), or nullopt if `text` is
/// neither or too large. The nearest one, except that a fraction of numbers above 2^53 is rounded
/// more than once.
std::optional<double> parseDouble(std::string_view text);

} // namespace formalrnm::ir
