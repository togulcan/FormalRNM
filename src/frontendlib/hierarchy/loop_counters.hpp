// SPDX-License-Identifier: MIT
//
// Finds module-level variables that only count loop iterations.
#pragma once

#include <unordered_set>

namespace slang::ast {
class InstanceSymbol;
class Symbol;
} // namespace slang::ast

namespace formalrnm::frontend {

/// Returns the variables of `top` and everything below it that are used in `for` loops only, by
/// loops that initialize them (`integer i; ... for (i = 0; i < N; i = i + 1)`). No value survives
/// such a loop, so every loop can have its own copy, even if several blocks share the variable.
std::unordered_set<const slang::ast::Symbol*> findLoopCounters(const slang::ast::InstanceSymbol& top);

} // namespace formalrnm::frontend
