// SPDX-License-Identifier: MIT
//
// Conversion: slang elaborated AST -> formalrnm::ir::TransitionSystem.
//
// Supported synthesizable subset:
//   * Module hierarchy (flattened), ports, generate-if/for blocks, user-defined nettypes
//   * 2-state `logic`/`bit`/integral bit-vectors (X/Z literals rejected) and exact rational `real`
//   * `assign`, `always_comb`, `always @*`, single-global-clock `always_ff` / `always @(edge clk)`
//     (explicit async reset branch supplies initial state; blocking + nonblocking updates
//     supported), `initial` and module-level variable initializers
//   * if/else, normal case, loops (static unroll), user functions, bit/part selects, aggregates
//   * $itor, $rtoi, $signed, $unsigned, $past (including gating), $rose/$fell/$stable/$changed
//   * Immediate & concurrent `assert`/`assume`/`restrict`/`cover` properties with clocking,
//     `disable iff`, `|->`, `|=>`, `##N`, `##[m:n]`
//
// See docs/SEMANTICS.md for exact semantic choices and rejected constructs.
#pragma once

#include "ir.hpp"

#include <stdexcept>
#include <string>

namespace formalrnm {

class Design;

/// Raised when the design uses a construct outside the supported subset.
class ConvertError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Orchestrates the two-pass AST -> TransitionSystem conversion pipeline.
class AstConverter {
public:
    explicit AstConverter(Design& design);

    /// Converts the elaborated top instance into a transition system.
    /// Throws ConvertError on unsupported constructs.
    ir::TransitionSystem convert();

private:
    Design& design_;
};

/// Converts the elaborated top instance of `design` into a transition system.
/// Throws ConvertError on unsupported constructs.
ir::TransitionSystem convert(Design& design);

} // namespace formalrnm
