// SPDX-License-Identifier: MIT
//
// Multi-clock / event-driven lowering (`ConvertOptions::multiClock`).
//
// One tick of the transition system is one simulation time slot. Within a slot, events are
// resolved in delta stages, as an event-driven simulator would:
//
//   stage 0   top-level inputs have changed, all registers still hold their old values
//   stage k   registers triggered at stage k-1 have additionally been updated
//
// A block triggers at stage k if one of its events occurs between stages k-1 and k. Its body
// reads stage-k values, i.e. registers *before* the updates of the same stage (non-blocking
// semantics). At stage 0, inputs that do not feed the block's own trigger are read with their
// value from just before the slot, like a flop sampling data ahead of its clock edge.
//
// Concurrent assertions sample all values from just before the slot of their clock edge
// (IEEE 1800 preponed region); `disable iff` is evaluated on current values at every tick.
//
// Asynchronous resets are ordinary events. In addition, a register holds its reset value for as
// long as the reset is active, also when simulation starts with the reset already asserted.
//
// A clock that depends, without delay, on a register it triggers has no bounded number of
// stages and is rejected.
#pragma once

#include "ir.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace formalrnm::frontend {

struct ClockEvent {
    enum class Edge : uint8_t { Pos, Neg, Change };

    ir::SignalId sigId = 0;
    Edge edge = Edge::Pos;
    /// Level events (`@(x)`) also fire at tick 0, where simulation assigns the first value.
    /// `@(edge x)` means `posedge x or negedge x`, which see no edge there.
    bool atStart = false;

    bool operator==(const ClockEvent&) const = default;
};

/// `reg` is assigned the constant `value` by every trigger of its block while `active` holds, and
/// `active` becoming true is itself a trigger.
struct AsyncReset {
    ir::SignalId reg = 0;
    ir::ExprPtr active;
    ir::ExprPtr value;
};

/// Everything converted under one sensitivity list (procedural block) or one property clock.
struct ClockRegion {
    std::vector<ClockEvent> events;
    std::string location;
    bool isProperty = false;                ///< Concurrent assertion: sampled-value semantics.
    ir::ExprPtr disable;                    ///< Property regions: current `disable iff` value.
    std::vector<ir::SignalId> registers;    ///< Driven by the block (State, `next` = body).
    std::vector<ir::SignalId> monitors;     ///< `$past` / sequence monitors to be clocked.
    std::vector<ir::SignalId> obligations;  ///< Subset of `monitors` cancelled by `disable iff`.
    std::vector<AsyncReset> asyncResets;    ///< Reset values that hold while the reset is active.
    std::vector<size_t> properties;         ///< Indices into `TransitionSystem::properties`.
};

/// Rewrites all regions onto the global tick. `ts` must be free of combinational loops.
/// Throws ConvertError on zero-delay event feedback.
void lowerClockRegions(ir::TransitionSystem& ts, const std::vector<ClockRegion>& regions);

} // namespace formalrnm::frontend
