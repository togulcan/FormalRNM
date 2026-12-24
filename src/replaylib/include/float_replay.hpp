// SPDX-License-Identifier: MIT
//
// Replays the traces of a report with 64-bit floating-point numbers. Proofs use exact numbers, so
// a trace may rely on a difference that rounding hides in a simulator.
#pragma once

#include "report.hpp"
#include "transition_system.hpp"

namespace formalrnm {

/// True if the report has a trace, and the design computes with reals.
bool needsFloatReplay(const ir::TransitionSystem& ts, const CheckReport& report);

/// Replays the traces of one design.
class FloatReplayer {
public:
    /// `proven` is the system that the traces belong to. `source` is the same design with the real
    /// operations of the source text (`AstConverter::convertForReplay`).
    FloatReplayer(const ir::TransitionSystem& source, const ir::TransitionSystem& proven) :
        source_(source), proven_(proven) {}

    /// Starts from the initial values and inputs of the trace, and computes everything else anew.
    /// Assumptions are not checked again: rounding breaks equalities between reals, which says
    /// nothing about the property.
    FloatReplay replay(const ir::Property& prop, const Counterexample& trace) const;

    /// Replays every trace, records the outcomes in the traces, and adds a warning for each trace
    /// that rounding invalidates. Verdicts stay as they are.
    void annotate(CheckReport& report) const;

private:
    const ir::TransitionSystem& source_;
    const ir::TransitionSystem& proven_;
};

} // namespace formalrnm
