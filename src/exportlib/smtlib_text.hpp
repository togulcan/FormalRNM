// SPDX-License-Identifier: MIT
//
// Lexical building blocks of SMT-LIB2: symbols, sorts, literals, and connectives.
#pragma once

#include "expr.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace formalrnm::smt {

/// Quotes a name with |bars| unless it is a simple symbol that is not reserved.
std::string quoteSymbol(std::string_view raw);

std::string formatSort(const ir::Sort& s);
/// An exact real literal from decimal, scientific, or "num/den" text.
std::string formatRealLiteral(std::string_view text);
std::string formatBvLiteral(const std::vector<bool>& bitsLsbFirst, uint32_t width);
std::string formatBvZero(uint32_t width);
std::string formatBvAllOnes(uint32_t width);
/// 2^width in decimal, for any width.
std::string pow2DecimalString(uint32_t width);

/// Conjunction and disjunction that drop neutral operands and `true`/`false` where possible.
std::string joinAnd(const std::vector<std::string>& terms);
std::string joinOr(const std::vector<std::string>& terms);

inline std::string equality(const std::string& a, const std::string& b) {
    return "(= " + a + " " + b + ")";
}

/// Allocates collision-free quoted identifiers.
class SymbolAllocator {
public:
    void reserve(const std::string& quoted) { used_.insert(quoted); }
    std::string alloc(std::string_view preferredRaw);

private:
    std::unordered_set<std::string> used_;
};

} // namespace formalrnm::smt
