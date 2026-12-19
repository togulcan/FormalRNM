// SPDX-License-Identifier: MIT
//
// Conversion: slang elaborated AST -> formalrnm::ir::TransitionSystem.
//
// Supported synthesizable subset (Phase 1):
//   * Module hierarchy (flattened), ports, generate-if/for blocks
//   * `logic`/`bit`/integral types (2-state bit-vectors) and `real`
//   * `assign`, `always_comb`, `always @*`, `always_ff` (single global clock;
//     reset branches provide initial values), `initial` constant init
//   * if/else, case, blocking + nonblocking assignments, bit/part selects
//   * $itor, $rtoi, $signed, $unsigned, $past
//   * Immediate `assert`/`assume` (with path conditions) and concurrent
//     `assert/assume property` with clocking, `disable iff`, `|->`, `|=>`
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
