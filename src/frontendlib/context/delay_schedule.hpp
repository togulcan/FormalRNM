// SPDX-License-Identifier: MIT
//
// Simulation time in multi-clock mode: when each process that contains delays (`always #5 ...`)
// runs.
//
// All delays are constant, so the order in which processes wake up is known. Usually it repeats
// after a few wake-ups. Then one register, the phase, says which wake-up comes next. Otherwise
// each process has a register for the time that it still has to wait.
//
// Time advances to the next wake-up whenever the hidden input `timebase` changes. Between two
// wake-ups the other inputs may change any number of times, but never at the same moment as the
// time advances: such a change is the same as one just before or just after it.
#pragma once

#include "clock_tracker.hpp"
#include "diagnostics.hpp"
#include "transition_system.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace formalrnm::frontend {

/// When the steps of one process run. Step k follows step k-1 after `delays[k]` femtoseconds.
struct Timeline {
    std::vector<uint64_t> delays;
    std::optional<size_t> loopStart; ///< The step that follows the last one, if any does.
    bool finishes = false; ///< The last step ends the simulation.
    std::string location;
};

/// The wake-ups of several processes: 0, 1, ..., and after the last one again `loopStart`.
struct WakeUps {
    using Step = std::pair<size_t, size_t>; ///< Index of the process and of its step.

    std::vector<std::vector<Step>> steps; ///< What runs at each wake-up; may be nothing.
    size_t loopStart = 0;
    bool finishes = false; ///< The simulation is over when the last wake-up is reached.
};

/// Plays through the delays. Returns nothing if more than `limit` wake-ups are needed.
std::optional<WakeUps> computeWakeUps(const std::vector<Timeline>& processes, size_t limit);

class DelaySchedule {
public:
    DelaySchedule(ir::TransitionSystem& ts, ClockTracker& clocks, Diagnostics& diag) :
        ts_(ts), clocks_(clocks), diag_(diag) {}

    /// Adds a process and returns the condition under which each of its steps runs.
    std::vector<ir::ExprPtr> addProcess(Timeline timeline);
    /// Notes what a step of the process added last reads, and what it assigns with `=`.
    void recordAccesses(size_t step, const std::vector<ir::ExprPtr>& reads,
                        std::set<ir::SignalId> writes);

    /// Occurs whenever the time advances.
    ClockEvent timeAdvances();
    /// Occurs right after that, when the non-blocking assignments of the processes take effect.
    ClockEvent assignmentsTakeEffect();
    /// Creates the register that holds the value of `reg` until then. The caller sets `next`.
    ir::SignalId addPending(ir::SignalId reg);

    /// Computes the schedule once all processes are known.
    void finalize();
    /// Relates the inputs to the time and hides the generated signals. Call after
    /// `lowerClockRegions`.
    void finishLowering();

private:
    struct Accesses {
        std::set<ir::SignalId> reads;
        std::set<ir::SignalId> writes;
    };

    ir::SignalId addHidden(const std::string& name, const ir::Sort& sort, ir::SignalKind kind);
    /// Adds a register that changes when the time advances.
    ir::SignalId addTimeRegister(const std::string& name, const ir::Sort& sort, uint64_t init);
    /// Without inputs, nothing can happen between two wake-ups: the time advances at every tick.
    void advanceAlways();
    void buildPhases(const WakeUps& wakeUps);
    void buildCountdowns();
    /// The condition under which `phase` is in the list, which is in ascending order.
    ir::ExprPtr phaseIsIn(const std::vector<size_t>& phases, size_t numPhases) const;
    /// Without `wakeUps`, any two steps are assumed to run at the same time.
    void warnAboutRaces(const std::optional<WakeUps>& wakeUps);
    /// Keeps the inputs stable while the time advances and after `$finish`.
    void holdInputs();

    ir::TransitionSystem& ts_;
    ClockTracker& clocks_;
    Diagnostics& diag_;
    std::vector<Timeline> processes_;
    std::vector<std::vector<ir::SignalId>> stepRuns_; ///< Per process and step.
    std::vector<std::vector<Accesses>> accesses_;     ///< Per process and step.
    std::optional<ir::SignalId> timebase_;
    std::optional<ir::SignalId> assignTick_;
    std::optional<ir::SignalId> phase_;
    /// The register that shows that the simulation is over, and its value then.
    std::optional<std::pair<ir::SignalId, uint64_t>> over_;
    std::vector<ir::SignalId> hidden_;
};

} // namespace formalrnm::frontend
