// SPDX-License-Identifier: MIT
//
// Conversion: slang elaborated AST -> formalrnm::ir::TransitionSystem.
//
// Supported synthesizable subset:
//   * Single posedge clock, 2-state bit-vectors (`logic`/`bit`/integral) and
//     mathematical `real` (exact rationals)
//   * Module hierarchy (flattened), ports, generate-if/for blocks, nettypes
//   * `assign`, `always_comb`, `always @*`, `always_ff @(posedge clk ...)`,
//     and `initial` constant initialization
//   * Explicit reset-state initialization via `ConvertOptions::reset` (never
//     inferred by signal name)
//   * Unsupported constructs (`always_latch`, level-sensitive `always @(sig)`,
//     `#delay`, multi-clock/negedge, blocking `=` to state in clocked blocks,
//     multi-driver conflicts, combinational loops) raise `ConvertError`.
#pragma once

#include "ir.hpp"

#include <optional>
#include <stdexcept>
#include <string>

namespace formalrnm {

class Design;

/// Raised when the design uses a construct outside the supported subset or
/// produces invalid IR (multi-driver conflicts, combinational loops, etc.).
class ConvertError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Explicit reset configuration used to populate `State::init` from matching
/// reset branches in `always_ff` blocks.
struct ResetConfig {
    std::string signal;    ///< Top-level 1-bit reset port/signal name (e.g. "rst_n").
    bool activeLow = true; ///< true for active-low (`!rst_n`), false for active-high (`rst`).

    bool operator==(const ResetConfig&) const = default;
};

/// Options controlling AST -> IR conversion semantics.
struct ConvertOptions {
    /// When set, overrides auto-inference and extracts `State::init` ONLY from
    /// reset branches matching this explicit signal and polarity (works for both
    /// synchronous `always_ff @(posedge clk)` and asynchronous reset blocks).
    std::optional<ResetConfig> reset;

    /// When true (default) and `reset` is unset, unambiguous structural async reset
    /// edges (`always_ff @(posedge clk or negedge R)` with top-level `if (!R)`, or
    /// `posedge R` with `if (R)`) automatically extract `State::init` with zero
    /// signal-name heuristics. Set to false (`--no-reset` / `set_reset -none`) to
    /// leave all registers without `initial` blocks unconstrained at cycle 0.
    bool autoAsyncReset = true;

    /// Maximum static unroll iterations for `for`, `foreach`, and `repeat` loops.
    uint32_t maxLoopIterations = 256;

    /// Maximum call nesting depth when inlining user-defined and nettype resolution functions.
    uint32_t maxInlineDepth = 16;

    bool operator==(const ConvertOptions&) const = default;
};

/// Orchestrates the multi-pass AST -> TransitionSystem conversion and validation pipeline.
class AstConverter {
public:
    explicit AstConverter(Design& design, ConvertOptions options = {});

    /// Converts and validates the elaborated top instance into a transition system.
    /// Throws ConvertError on unsupported constructs or IR validation failures.
    ir::TransitionSystem convert();

private:
    Design& design_;
    ConvertOptions options_;
};

/// Converts and validates the elaborated top instance of `design` into a transition system.
/// Throws ConvertError on unsupported constructs or IR validation failures.
ir::TransitionSystem convert(Design& design, const ConvertOptions& options = {});

} // namespace formalrnm
