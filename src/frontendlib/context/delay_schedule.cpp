// SPDX-License-Identifier: MIT
#include "delay_schedule.hpp"

#include "expr_visitor.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <map>
#include <numeric>

namespace formalrnm::frontend {

namespace {

/// With more phases than this, the conditions for the steps get larger than those of countdowns.
constexpr size_t kMaxPhases = 48;
constexpr size_t kDone = std::numeric_limits<size_t>::max();

ir::ExprPtr mkEq(const ir::ExprPtr& a, const ir::ExprPtr& b) {
    return ir::mkExpr(ir::Op::Eq, ir::Sort::boolean(), {a, b});
}

ir::ExprPtr mkEq(const ir::ExprPtr& a, uint64_t value) {
    return mkEq(a, ir::mkBV(value, a->sort.width));
}

ir::Sort sortFor(uint64_t maxValue) {
    return ir::Sort::bv(static_cast<uint32_t>(std::max(1, std::bit_width(maxValue))));
}

} // namespace

std::optional<WakeUps> computeWakeUps(const std::vector<Timeline>& processes, size_t limit) {
    /// The next step of a process and the time until it runs.
    using Pending = std::pair<size_t, uint64_t>;
    std::vector<Pending> pending;
    for (const auto& process : processes) {
        pending.push_back(process.delays.empty() ? Pending{kDone, 0}
                                                 : Pending{0, process.delays.front()});
    }
    WakeUps out;
    std::map<std::vector<Pending>, size_t> seen;
    while (true) {
        const auto [it, isNew] = seen.emplace(pending, out.steps.size());
        if (!isNew) {
            out.loopStart = it->second;
            return out;
        }
        if (out.steps.size() == limit)
            return std::nullopt;

        uint64_t wait = std::numeric_limits<uint64_t>::max();
        for (const auto& [step, delay] : pending) {
            if (step != kDone)
                wait = std::min(wait, delay);
        }
        auto& running = out.steps.emplace_back();
        for (size_t p = 0; p < processes.size(); ++p) {
            auto& [step, delay] = pending[p];
            if (step == kDone)
                continue;
            delay -= wait;
            if (delay != 0)
                continue;
            running.emplace_back(p, step);
            const auto& process = processes[p];
            if (step + 1 < process.delays.size()) {
                ++step;
            } else if (process.finishes) {
                out.finishes = true;
            } else {
                step = process.loopStart.value_or(kDone);
            }
            if (step != kDone && !out.finishes)
                delay = process.delays[step];
        }
        if (out.finishes) {
            out.loopStart = out.steps.size();
            out.steps.emplace_back(); // nothing runs any more
            return out;
        }
    }
}

// --- Processes ----------------------------------------------------------------

ir::SignalId DelaySchedule::addHidden(const std::string& name, const ir::Sort& sort,
                                      ir::SignalKind kind) {
    // They become monitors only after the lowering, which does not re-time monitors.
    const auto id = ts_.addSignal({.name = "__delay_" + name, .sort = sort, .kind = kind});
    hidden_.push_back(id);
    return id;
}

ir::SignalId DelaySchedule::addTimeRegister(const std::string& name, const ir::Sort& sort,
                                            uint64_t init) {
    const ClockTracker::RegionScope region(clocks_, /*isProperty=*/false, {});
    clocks_.setRegionEvents({timeAdvances()});
    const auto id = addHidden(name, sort, ir::SignalKind::State);
    ts_.signals[id].init = ir::mkBV(init, sort.width);
    clocks_.currentRegion()->registers.push_back(id);
    return id;
}

std::vector<ir::ExprPtr> DelaySchedule::addProcess(Timeline timeline) {
    auto& runs = stepRuns_.emplace_back();
    std::vector<ir::ExprPtr> conditions;
    for (size_t k = 0; k < timeline.delays.size(); ++k) {
        runs.push_back(addHidden("p" + std::to_string(processes_.size()) + "_step" +
                                     std::to_string(k),
                                 ir::Sort::boolean(), ir::SignalKind::Wire));
        conditions.push_back(ts_.ref(runs.back()));
    }
    accesses_.emplace_back(timeline.delays.size());
    processes_.push_back(std::move(timeline));
    return conditions;
}

void DelaySchedule::recordAccesses(size_t step, const std::vector<ir::ExprPtr>& reads,
                                   std::set<ir::SignalId> writes) {
    auto& accesses = accesses_.back().at(step);
    ir::VisitedSet visited;
    for (const auto& e : reads)
        ir::forEachVar(e, visited, [&](ir::SignalId id) { accesses.reads.insert(id); });
    accesses.writes = std::move(writes);
}

ClockEvent DelaySchedule::timeAdvances() {
    if (!timebase_)
        timebase_ = addHidden("timebase", ir::Sort::boolean(), ir::SignalKind::Input);
    return {*timebase_, ClockEvent::Edge::Change};
}

ClockEvent DelaySchedule::assignmentsTakeEffect() {
    if (!assignTick_) {
        assignTick_ = addTimeRegister("assign_tick", ir::Sort::boolean(), 0);
        ts_.signals[*assignTick_].next = ir::mkNot(ts_.ref(*assignTick_));
    }
    return {*assignTick_, ClockEvent::Edge::Change};
}

ir::SignalId DelaySchedule::addPending(ir::SignalId reg) {
    const auto id =
        addHidden("pending_" + ts_.signals[reg].name, ts_.signals[reg].sort, ir::SignalKind::State);
    clocks_.currentRegion()->registers.push_back(id);
    return id;
}

// --- Schedule -------------------------------------------------------------------

void DelaySchedule::advanceAlways() {
    if (!timebase_)
        return;
    for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
        if (ts_.signals[id].kind == ir::SignalKind::Input && id != *timebase_)
            return;
    }
    auto& sig = ts_.signals[*timebase_];
    sig.kind = ir::SignalKind::State;
    sig.init = ir::mkFalse();
    sig.next = ir::mkNot(ts_.ref(*timebase_));
}

ir::ExprPtr DelaySchedule::phaseIsIn(const std::vector<size_t>& phases, size_t numPhases) const {
    const auto anyOf = [&](const std::vector<size_t>& list) {
        ir::ExprPtr any = ir::mkFalse();
        for (const size_t phase : list)
            any = ir::mkOr(any, mkEq(ts_.ref(*phase_), phase));
        return any;
    };
    if (2 * phases.size() <= numPhases)
        return anyOf(phases);
    std::vector<size_t> others;
    for (size_t phase = 0; phase < numPhases; ++phase) {
        if (!std::ranges::binary_search(phases, phase))
            others.push_back(phase);
    }
    return ir::mkNot(anyOf(others));
}

void DelaySchedule::buildPhases(const WakeUps& wakeUps) {
    const size_t numPhases = wakeUps.steps.size();
    if (numPhases > 1) {
        const auto sort = sortFor(numPhases - 1);
        phase_ = addTimeRegister("phase", sort, 0);
        const ir::ExprPtr phase = ts_.ref(*phase_);
        // Induction also starts in phases that do not exist; they must not last.
        const ir::ExprPtr isLast = ir::mkExpr(ir::Op::Ge, ir::Sort::boolean(),
                                              {phase, ir::mkBV(numPhases - 1, sort.width)});
        ts_.signals[*phase_].next =
            ir::mkIte(isLast, ir::mkBV(wakeUps.loopStart, sort.width),
                      ir::mkExpr(ir::Op::Add, sort, {phase, ir::mkBV(1, sort.width)}));
    }
    std::vector<std::vector<std::vector<size_t>>> phasesOf(processes_.size());
    for (size_t p = 0; p < processes_.size(); ++p)
        phasesOf[p].resize(processes_[p].delays.size());
    for (size_t phase = 0; phase < numPhases; ++phase) {
        for (const auto& [process, step] : wakeUps.steps[phase])
            phasesOf[process][step].push_back(phase);
    }
    for (size_t p = 0; p < processes_.size(); ++p) {
        for (size_t k = 0; k < phasesOf[p].size(); ++k)
            ts_.signals[stepRuns_[p][k]].def = phaseIsIn(phasesOf[p][k], numPhases);
    }
    if (wakeUps.finishes)
        over_ = {*phase_, numPhases - 1};
}

void DelaySchedule::buildCountdowns() {
    uint64_t unit = 0;
    uint64_t longest = 0;
    for (const auto& process : processes_) {
        for (const auto delay : process.delays) {
            unit = std::gcd(unit, delay);
            longest = std::max(longest, delay);
        }
    }
    // A process that has ended waits longer than all others.
    const uint64_t never = longest / unit + 1;
    const auto sort = sortFor(never);

    struct Countdown {
        ir::SignalId remaining = 0;
        ir::SignalId step = 0;
    };
    std::vector<Countdown> countdowns;
    ir::ExprPtr wait = ir::mkBV(never, sort.width);
    for (size_t p = 0; p < processes_.size(); ++p) {
        const std::string name = "p" + std::to_string(p);
        const auto& delays = processes_[p].delays;
        Countdown c;
        c.remaining = addTimeRegister(name + "_remaining", sort, delays.front() / unit);
        c.step = addTimeRegister(name + "_next_step", sortFor(delays.size()), 0);
        const ir::ExprPtr remaining = ts_.ref(c.remaining);
        wait = ir::mkIte(ir::mkExpr(ir::Op::Lt, ir::Sort::boolean(), {remaining, wait}),
                         remaining, wait);
        countdowns.push_back(std::move(c));
    }
    const auto waitId = addHidden("wait", sort, ir::SignalKind::Wire);
    ts_.signals[waitId].def = wait;
    wait = ts_.ref(waitId);

    ir::ExprPtr running = ir::mkNot(mkEq(wait, never));
    ir::ExprPtr finishes = ir::mkFalse();
    if (std::ranges::any_of(processes_, &Timeline::finishes)) {
        over_ = {addTimeRegister("over", ir::Sort::boolean(), 0), 1};
        running = ir::mkAnd(running, ir::mkNot(ts_.ref(over_->first)));
    }
    for (size_t p = 0; p < processes_.size(); ++p) {
        const auto& process = processes_[p];
        const auto& c = countdowns[p];
        const ir::ExprPtr remaining = ts_.ref(c.remaining);
        const ir::ExprPtr step = ts_.ref(c.step);
        const ir::ExprPtr wakesUp = ir::mkAnd(running, mkEq(remaining, wait));
        const size_t numSteps = process.delays.size();
        ir::ExprPtr nextStep = step;
        ir::ExprPtr nextRemaining =
            ir::mkIte(mkEq(remaining, never), remaining,
                      ir::mkExpr(ir::Op::Sub, sort, {remaining, wait}));
        for (size_t k = 0; k < numSteps; ++k) {
            const auto runId = stepRuns_[p][k];
            ts_.signals[runId].def = ir::mkAnd(wakesUp, mkEq(step, k));
            const ir::ExprPtr runs = ts_.ref(runId);
            const size_t next = k + 1 < numSteps ? k + 1 : process.loopStart.value_or(numSteps);
            const uint64_t delay = next < numSteps ? process.delays[next] / unit : never;
            nextStep = ir::mkIte(runs, ir::mkBV(next, step->sort.width), nextStep);
            nextRemaining = ir::mkIte(runs, ir::mkBV(delay, sort.width), nextRemaining);
            if (process.finishes && k + 1 == numSteps)
                finishes = ir::mkOr(finishes, runs);
        }
        ts_.signals[c.step].next = nextStep;
        ts_.signals[c.remaining].next = nextRemaining;
    }
    if (over_)
        ts_.signals[over_->first].next = ir::mkOr(ts_.ref(over_->first), finishes);
}

void DelaySchedule::warnAboutRaces(const std::optional<WakeUps>& wakeUps) {
    // A step also reads what the wires it reads depend on.
    for (auto& process : accesses_) {
        for (auto& [reads, writes] : process) {
            std::vector<ir::SignalId> work(reads.begin(), reads.end());
            ir::VisitedSet visited;
            while (!work.empty()) {
                const auto id = work.back();
                work.pop_back();
                if (ts_.signals[id].kind != ir::SignalKind::Wire)
                    continue;
                ir::forEachVar(ts_.signals[id].def, visited, [&](ir::SignalId v) {
                    if (reads.insert(v).second)
                        work.push_back(v);
                });
            }
        }
    }
    const auto check = [&](const WakeUps::Step& reader, const WakeUps::Step& writer) {
        const auto& reads = accesses_[reader.first][reader.second].reads;
        for (const auto id : accesses_[writer.first][writer.second].writes) {
            if (!reads.contains(id))
                continue;
            diag_.warnOnce("race: the process" + atLocation(processes_[reader.first].location) +
                           " can read '" + ts_.signals[id].name +
                           "' at the same time as the process" +
                           atLocation(processes_[writer.first].location) +
                           " assigns it; it is assumed to read the old value, but a simulator may "
                           "run the processes in any order");
        }
    };
    std::vector<std::vector<WakeUps::Step>> groups;
    if (wakeUps) {
        groups = wakeUps->steps;
    } else {
        auto& all = groups.emplace_back();
        for (size_t p = 0; p < processes_.size(); ++p) {
            for (size_t k = 0; k < processes_[p].delays.size(); ++k)
                all.emplace_back(p, k);
        }
    }
    for (const auto& running : groups) {
        for (const auto& reader : running) {
            for (const auto& writer : running) {
                if (reader.first != writer.first)
                    check(reader, writer);
            }
        }
    }
}

void DelaySchedule::finalize() {
    if (processes_.empty())
        return;
    const auto wakeUps = computeWakeUps(processes_, kMaxPhases);
    if (wakeUps)
        buildPhases(*wakeUps);
    else
        buildCountdowns();
    warnAboutRaces(wakeUps);
    advanceAlways();
}

// --- Inputs -----------------------------------------------------------------------

void DelaySchedule::holdInputs() {
    const auto previous = [&](ir::SignalId id) { // recorded by the lowering
        return ts_.find("__mon_prev_" + ts_.signals[id].name);
    };
    const auto lastTimebase = timebase_ ? previous(*timebase_) : std::nullopt;
    if (!lastTimebase)
        return; // no process assigns or checks anything after a delay

    ir::ExprPtr hold = ir::mkExpr(ir::Op::Ne, ir::Sort::boolean(),
                                  {ts_.ref(*timebase_), ts_.ref(*lastTimebase)});
    if (over_)
        hold = ir::mkOr(hold, mkEq(ts_.ref(previous(over_->first).value()), over_->second));
    const auto holdId = addHidden("hold_inputs", ir::Sort::boolean(), ir::SignalKind::Wire);
    ts_.signals[holdId].def = hold;

    const auto numSignals = static_cast<ir::SignalId>(ts_.signals.size());
    for (ir::SignalId id = 0; id < numSignals; ++id) {
        // Generated inputs stand for unknown values, which need no particular waveform.
        if (ts_.signals[id].kind != ir::SignalKind::Input || ts_.signals[id].name.starts_with("__"))
            continue;
        const std::string name = ts_.signals[id].name;
        const ir::Sort sort = ts_.signals[id].sort;
        const auto free = addHidden("free_" + name, sort, ir::SignalKind::Input);
        auto last = previous(id);
        if (!last) {
            last = addHidden("last_" + name, sort, ir::SignalKind::State);
            ts_.signals[*last].next = ts_.ref(id);
        }
        ts_.signals[*last].init = ts_.ref(free);
        ts_.signals[id].kind = ir::SignalKind::Wire;
        ts_.signals[id].def = ir::mkIte(ts_.ref(holdId), ts_.ref(*last), ts_.ref(free));
    }
}

void DelaySchedule::finishLowering() {
    holdInputs();
    for (const auto id : hidden_)
        ts_.signals[id].isMonitor = true;
}

} // namespace formalrnm::frontend
