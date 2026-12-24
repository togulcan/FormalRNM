// SPDX-License-Identifier: MIT
// Completes the trace of a pruned design with the signals that pruning removed.
#pragma once

#include "coi.hpp"
#include "trace.hpp"

#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace formalrnm::prover {

/// Rebuilding is cosmetic, so it is bounded: `timeoutMs` in total, or `kDefaultTimeoutMs` when 0.
class TraceLifter {
public:
    static constexpr uint32_t kDefaultTimeoutMs = 10000;

    TraceLifter(const ir::TransitionSystem& origTs, const CoiResult& coi, uint32_t timeoutMs = 0);

    /// The trace over the signals of the original design. If rebuilding fails, the pruned
    /// signals are marked unknown and `Counterexample::warning` tells why.
    Counterexample lift(const Counterexample& pruned);

private:
    /// Why a cycle could not be rebuilt.
    struct Failure : std::runtime_error {
        using std::runtime_error::runtime_error;
    };

    /// Values for all signals at `cycle` that agree with the pruned trace, and that follow from
    /// the complete cycle `previous` unless it is null.
    TraceCycle liftCycle(const TraceCycle& pruned, const TraceCycle* previous,
                         uint32_t cycle) const;
    Counterexample markUnknown(const Counterexample& pruned, const std::string& reason) const;

    const ir::TransitionSystem& origTs_;
    const CoiResult& coi_;
    std::chrono::milliseconds budget_;
    std::chrono::steady_clock::time_point deadline_;
};

} // namespace formalrnm::prover
