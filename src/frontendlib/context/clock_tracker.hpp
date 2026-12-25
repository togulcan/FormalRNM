// SPDX-License-Identifier: MIT
//
// Clock and event controls: which code belongs to which clock.
#pragma once

#include "diagnostics.hpp"
#include "multi_clock.hpp"
#include "symbol_table.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace slang::ast {
class SignalEventControl;
class TimingControl;
} // namespace slang::ast

namespace formalrnm::frontend {

/// In single-clock mode, collects every use of a clock and checks that they agree. In multi-clock
/// mode, groups registers, monitors, and properties into regions with their own events.
class ClockTracker {
public:
    ClockTracker(ir::TransitionSystem& ts, const SymbolTable& symbols, const Diagnostics& diag,
                 bool multiClock) :
        ts_(ts), symbols_(symbols), diag_(diag), multiClock_(multiClock) {}

    bool multiClock() const { return multiClock_; }

    // --- Single-clock mode ---

    /// Checks an edge event and returns its signal.
    ir::SignalId validateEdgeEvent(const slang::ast::SignalEventControl& ev, bool& isPosEdge) const;
    void recordUse(ir::SignalId sigId, bool isPosEdge, std::string location);
    /// Adds a clock that a process with delays generates. It takes the place of a top-level input.
    void addGeneratedClock(ir::SignalId sigId, std::string location) {
        generated_.push_back({sigId, true, std::move(location)});
    }
    /// Checks that all uses agree on one top-level clock and edge, and marks that signal.
    void finalizeGlobalClock();

    // --- Multi-clock mode ---

    /// RAII scope: monitors, registers and properties created inside belong to one clock region
    /// (a no-op in single-clock mode).
    class RegionScope {
    public:
        RegionScope(ClockTracker& clocks, bool isProperty, std::string location);
        ~RegionScope() { clocks_.current_ = prev_; }

        RegionScope(const RegionScope&) = delete;
        RegionScope& operator=(const RegionScope&) = delete;

    private:
        ClockTracker& clocks_;
        std::optional<size_t> prev_;
    };

    /// Resolves one sensitivity-list entry (edge or level-sensitive).
    ClockEvent resolveEvent(const slang::ast::SignalEventControl& ev) const;
    /// The region being converted; null in single-clock mode and outside clocked code.
    ClockRegion* currentRegion() { return current_ ? &regions_[*current_] : nullptr; }
    void setRegionEvents(std::vector<ClockEvent> events);
    /// Gives a concurrent assertion without its own clock the one of the enclosing block.
    void inheritRegionEvents();
    /// Forgets the properties with an index of `count` or more.
    void truncateProperties(size_t count);
    const std::vector<ClockRegion>& regions() const { return regions_; }

    // --- Both modes ---

    /// Records the clock of an assertion or sampled value function.
    void recordClockingEvent(const slang::ast::TimingControl& timing);

private:
    struct ClockUse {
        ir::SignalId sigId = 0;
        bool isPosEdge = true;
        std::string location;
    };

    void recordRegionEvent(const slang::ast::TimingControl& timing);

    ir::TransitionSystem& ts_;
    const SymbolTable& symbols_;
    const Diagnostics& diag_;
    bool multiClock_;
    std::vector<ClockUse> uses_;
    std::vector<ClockUse> generated_;
    std::vector<ClockRegion> regions_;
    std::vector<std::optional<size_t>> parents_; ///< The enclosing region of each region.
    std::optional<size_t> current_;
};

} // namespace formalrnm::frontend
