// SPDX-License-Identifier: MIT
//
// Conversion: slang elaborated AST -> formalrnm::ir::TransitionSystem.
//
// Supported synthesizable subset:
//   * Single global clock (posedge or negedge), or any clocks and events with
//     `ConvertOptions::multiClock`; 2-state bit-vectors (X/Z literals become arbitrary values)
//     and exact rational `real`
//   * Module hierarchy (flattened), arrays of instances, ports, interfaces with modports,
//     generate-if/for blocks, gate primitives (and/or/xor/buf/not...), user-defined nettypes
//   * `assign`, `always_comb`, `always @*`, single-global-clock `always_ff` / `always @(edge clk)`
//     (structural async-reset auto-inference or explicit `ConvertOptions::reset`; blocking +
//     nonblocking updates supported), `initial` and module-level variable initializers
//   * Constant delays in `always` and `initial` blocks (`always #5 clk = ~clk;`): any with
//     `ConvertOptions::multiClock`, else only to generate the clock
//   * if/else, case/casez/casex/case inside, static loops (configurable cap), user functions and tasks (configurable
//     depth), packed/unpacked structs & arrays, bit/part/element selects with constant or
//     signal-valued indices (memories)
//   * $itor, $rtoi, $signed, $unsigned, $past (including gating), $rose/$fell/$stable/$changed,
//     $countones/$onehot/$onehot0, integer powers of reals
//   * Immediate & concurrent `assert`/`assume`/`restrict`/`cover` properties with clocking,
//     `disable iff` (also `default`), `|->`, `|=>`, `##N`, `##[m:n]`, `[*m:n]`, and named
//     properties and sequences
//   Anything else raises `ConvertError` with its source location; nothing is skipped silently.
//
// See docs/SEMANTICS.md for exact semantic choices and rejected constructs.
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

    /// When true, clocks are ordinary signals and one tick is one simulation time slot instead
    /// of one cycle of a single global clock. Enables multiple clocks, both edges, derived
    /// clocks (`@(posedge comp_out)`) and level-sensitive events (`@(vin)`). A clock period
    /// then takes at least two ticks. See docs/SEMANTICS.md.
    bool multiClock = false;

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

    /// Converts the design for replaying traces as a simulator would: real operations stay as
    /// written, and those on constants are computed with 64-bit floating-point numbers. `convert`
    /// instead rewrites them exactly (`x / 10.0` to `x * (1/10)`), which rounds differently.
    /// The result has the same properties, but must not be proven.
    ir::TransitionSystem convertForReplay();

private:
    ir::TransitionSystem run(bool floatingPoint);

    Design& design_;
    ConvertOptions options_;
};

/// Converts and validates the elaborated top instance of `design` into a transition system.
/// Throws ConvertError on unsupported constructs or IR validation failures.
ir::TransitionSystem convert(Design& design, const ConvertOptions& options = {});

} // namespace formalrnm
