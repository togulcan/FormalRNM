// SPDX-License-Identifier: MIT
#include "process_converter.hpp"

#include "convert.hpp"
#include "expr_visitor.hpp"
#include "loop_check.hpp"
#include "stmt_converter.hpp"
#include "substitution.hpp"
#include "type_converter.hpp"

#include <slang/ast/Statement.h>
#include <slang/ast/TimingControl.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/statements/MiscStatements.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/Type.h>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace formalrnm::frontend {

namespace ast = slang::ast;

void ProcessConverter::convert(const ast::ProceduralBlockSymbol& proc) {
    const ast::Statement& body = proc.getBody();
    const std::string loc = ctx_.locString(proc.location);

    if (proc.isFromAssertion) {
        Env env;
        stmt_.convert(body, {env, env, ir::mkTrue()});
        return;
    }
    if (TimedProcessBuilder::applies(proc)) {
        convertTimed(TimedProcessBuilder(ctx_).build(proc));
        return;
    }
    switch (proc.procedureKind) {
        case ast::ProceduralBlockKind::AlwaysComb: convertCombinational(body, loc); return;
        case ast::ProceduralBlockKind::AlwaysLatch:
            throw ConvertError("always_latch (level-sensitive latches) is not supported" +
                               atLocation(loc));
        case ast::ProceduralBlockKind::AlwaysFF:
            convertSequential(body, /*isAlwaysFF=*/true, loc);
            return;
        case ast::ProceduralBlockKind::Always:
            convertSequential(body, /*isAlwaysFF=*/false, loc);
            return;
        case ast::ProceduralBlockKind::Initial:
            convertInitial({.start = {{&body, {}}}}, loc);
            return;
        default: throw ConvertError("unsupported procedural block kind");
    }
}

std::vector<ir::SignalId> ProcessConverter::convertCombinational(const ast::Statement& body,
                                                                 const std::string& loc) {
    std::vector<ir::SignalId> driven;
    Env blocking;
    Env nba;
    stmt_.clearHeldSignals();
    const auto region = stmt_.enterRegion(Region::Combinational);
    stmt_.convert(body, {blocking, nba, ir::mkTrue()});
    if (!nba.empty()) {
        throw ConvertError(
            "non-blocking assignment (<=) is not supported inside a combinational block");
    }
    for (const auto& [key, val] : blocking) {
        const auto id = ctx_.findSignal(key);
        if (!id)
            continue;
        ctx_.drivers().bindWire(*id, val, loc);
        driven.push_back(*id);
        if (stmt_.wasHeld(*id) && hasWireSelfLoop(ts(), *id)) {
            throw ConvertError("latch inferred for '" + ts().signals[*id].name + "'" +
                               atLocation(loc) +
                               ": not assigned on all paths of the combinational block (assign a "
                               "default value first, or add the missing else/default branch)");
        }
    }
    return driven;
}

void ProcessConverter::convertLevelSensitive(const ast::Statement& body, const EventList& events,
                                             const std::string& loc) {
    std::unordered_set<ir::SignalId> listed;
    for (const auto* ev : events) {
        const auto* name = ev->expr.as_if<ast::ValueExpressionBase>();
        const auto id = name ? ctx_.findSignal(&name->symbol) : std::nullopt;
        if (!id || ev->iffCondition) {
            throw ConvertError("unsupported expression in a level-sensitive event list" +
                               atLocation(loc) + " (use always_comb / always @*)");
        }
        listed.insert(*id);
    }
    const size_t numProperties = ts().properties.size();
    const std::vector<ir::SignalId> driven = convertCombinational(body, loc);

    ir::VisitedSet visited;
    const auto requireListed = [&](const ir::ExprPtr& value) {
        ir::forEachVar(value, visited, [&](ir::SignalId id) {
            if (!listed.contains(id)) {
                throw ConvertError(
                    "'" + ts().signals[id].name +
                    "' is read but missing in the sensitivity list of the block" +
                    atLocation(loc) +
                    ", which then keeps an old value (use always_comb / always @* for "
                    "combinational logic, or --multiclock)");
            }
        });
    };
    for (const ir::SignalId id : driven)
        requireListed(ts().signals[id].def);
    for (size_t i = numProperties; i < ts().properties.size(); ++i) {
        requireListed(ts().properties[i].enable);
        requireListed(ts().properties[i].cond);
    }
}

void ProcessConverter::convertInitial(const StartCode& code, const std::string& loc) {
    Env blocking;
    Env nba;
    const auto region = stmt_.enterRegion(Region::Initial);
    const size_t firstProperty = ts().properties.size();
    for (const auto& [stmt, label] : code.start)
        stmt_.convert(*stmt, {blocking, nba, ir::mkTrue(), /*isSequential=*/code.isTimed}, label);
    const size_t firstSettled = ts().properties.size();

    Updates updates;
    for (const auto& [key, val] : blocking) {
        if (!nba.contains(key) && ctx_.findSignal(key))
            updates.push_back({key, *ctx_.findSignal(key), val, {}});
    }
    for (const auto& [key, val] : nba) {
        const auto id = ctx_.findSignal(key).value();
        updates.push_back({key, id, val, valueBeforeStart(key, id)});
    }
    readOldValues(updates, firstProperty);
    // The settled value of a variable is the one that it has at the end of tick 0.
    Env locals;
    for (const auto& [key, val] : blocking) {
        if (!ctx_.findSignal(key))
            locals[key] = val;
    }
    for (const auto& [stmt, label] : code.settledChecks)
        stmt_.convert(*stmt, {locals, nba, ir::mkTrue()}, label);
    for (size_t i = firstProperty; i < ts().properties.size(); ++i)
        ctx_.checkOnlyAtStart(i, /*isSettled=*/i >= firstSettled);
    for (const auto& [key, id, val, before] : updates) {
        ctx_.drivers().bindExplicitInit(id, val, /*fromVarDecl=*/false, loc);
        if (before)
            ctx_.drivers().bindValueBeforeStart(id, before);
    }
}

ir::ExprPtr ProcessConverter::valueBeforeStart(const EnvKey& key, ir::SignalId id) {
    if (const auto init = ctx_.drivers().declaredInit(id))
        return init;
    const auto& sig = ts().signals[id];
    const auto& type = key.root->as<ast::ValueSymbol>().getType();
    for (const auto& leaf : TypeConverter::flattenLeaves(type)) {
        if (leaf.suffix == key.path && !leaf.fourState)
            return TypeConverter::defaultZero(leaf.sort);
    }
    const std::string name = sig.name;
    const std::string location = sig.location;
    return ctx_.prunableUnknown(name, sig.sort, location,
                                "'" + name + "'" + atLocation(location) +
                                    " is read before it has a value; its value is then arbitrary");
}

void ProcessConverter::readOldValues(Updates& updates, size_t firstProperty) {
    // A reference to a variable means its value at tick 0, which is the one that the block leaves.
    std::unordered_map<ir::SignalId, const EnvKey*> written;
    for (const auto& update : updates)
        written.emplace(update.id, &update.key);
    std::unordered_map<ir::SignalId, ir::ExprPtr> oldValues;
    ir::Substitution substitution([&](ir::SignalId id) -> ir::ExprPtr {
        const auto it = written.find(id);
        if (it == written.end())
            return nullptr;
        ir::ExprPtr& old = oldValues[id];
        if (!old)
            old = valueBeforeStart(*it->second, id);
        return old;
    });
    for (auto& update : updates)
        update.value = substitution.apply(update.value);
    for (size_t i = firstProperty; i < ts().properties.size(); ++i)
        ts().properties[i].forEachExpr([&](ir::ExprPtr& e) { e = substitution.apply(e); });
}

// --- Delays -----------------------------------------------------------------------

void ProcessConverter::convertTimed(const TimedProcess& process) {
    // Local variables may hold values that were read before non-blocking assignments took effect,
    // which exist in multi-clock mode only.
    const bool multiClock = ctx_.clocks().multiClock();
    if (process.onlyChecksSettledValues() && (!multiClock || process.locals.empty())) {
        StartCode code{.start = process.start};
        for (const auto& step : process.steps)
            code.settledChecks.insert(code.settledChecks.end(), step.body.begin(), step.body.end());
        convertInitial(code, process.location);
        return;
    }
    if (!multiClock) {
        const auto clock = process.generatedClock(ctx_);
        if (!clock) {
            throw ConvertError("the process with delays" + atLocation(process.location) +
                               " needs --multiclock; without it, the only process with "
                               "timing/delay control may be one that generates the clock, like "
                               "`always #5 clk = ~clk;`");
        }
        ctx_.drivers().bindGeneratedClock(*clock, process.location);
        ctx_.clocks().addGeneratedClock(*clock, process.location);
        return;
    }
    const auto timed = stmt_.enterTimedProcess();
    for (const auto* var : process.locals)
        stmt_.declarePersistent(*var);
    convertInitial({.start = process.start, .isTimed = true}, process.location);
    convertSteps(process);
}

void ProcessConverter::convertSteps(const TimedProcess& process) {
    Timeline timeline{.loopStart = process.loopStart,
                      .finishes = process.finishes,
                      .location = process.location};
    for (const auto& step : process.steps)
        timeline.delays.push_back(step.delay);
    const auto runs = ctx_.delays().addProcess(std::move(timeline));

    using NextValues = std::map<ir::SignalId, ir::ExprPtr>;
    NextValues blockingUpdates;
    NextValues nbaUpdates;
    const auto location = process.location;
    const ClockTracker::RegionScope region(ctx_.clocks(), /*isProperty=*/false, location);
    ctx_.clocks().setRegionEvents({ctx_.delays().timeAdvances()});
    for (size_t k = 0; k < process.steps.size(); ++k) {
        Env blocking;
        Env nba;
        const size_t firstProperty = ts().properties.size();
        const auto clocked = stmt_.enterRegion(Region::Clocked);
        for (const auto& [stmt, label] : process.steps[k].body)
            stmt_.convert(*stmt, {blocking, nba, runs[k], /*isSequential=*/true}, label);

        std::vector<ir::ExprPtr> reads;
        std::set<ir::SignalId> writes;
        const auto collect = [&](const Env& env, NextValues& updates) {
            for (const auto& [key, val] : env) {
                const auto id = ctx_.findSignal(key);
                if (!id)
                    continue;
                reads.push_back(val);
                ir::ExprPtr& next = updates.try_emplace(*id, ts().ref(*id)).first->second;
                next = ir::mkIte(runs[k], val, next);
                if (&env == &blocking)
                    writes.insert(*id);
            }
        };
        collect(blocking, blockingUpdates);
        collect(nba, nbaUpdates);
        for (size_t i = firstProperty; i < ts().properties.size(); ++i)
            ts().properties[i].forEachExpr([&](const ir::ExprPtr& e) { reads.push_back(e); });
        ctx_.delays().recordAccesses(k, reads, std::move(writes));
    }
    for (const auto& [id, next] : blockingUpdates) {
        if (nbaUpdates.contains(id)) {
            throw ConvertError("'" + ts().signals[id].name +
                               "' is assigned with both `=` and `<=` after a delay" +
                               atLocation(location) + ", which is not supported");
        }
        ctx_.bindStateNext(id, next, location);
    }
    if (nbaUpdates.empty())
        return;

    // A block that the assignments with `=` trigger still sees the old values of the others.
    const ClockEvent takeEffect = ctx_.delays().assignmentsTakeEffect();
    std::vector<std::pair<ir::SignalId, ir::SignalId>> pending;
    for (const auto& [id, next] : nbaUpdates) {
        pending.emplace_back(id, ctx_.delays().addPending(id));
        ts().signals[pending.back().second].next = next;
    }
    const ClockTracker::RegionScope nbaRegion(ctx_.clocks(), /*isProperty=*/false, location);
    ctx_.clocks().setRegionEvents({takeEffect});
    for (const auto& [id, value] : pending)
        ctx_.bindStateNext(id, ts().ref(value), location);
}

// --- Clocked blocks -----------------------------------------------------------------

ProcessConverter::EventList ProcessConverter::signalEvents(const ast::TimingControl& timing,
                                                           const std::string& loc) {
    if (const auto* single = timing.as_if<ast::SignalEventControl>())
        return {single};
    const auto* list = timing.as_if<ast::EventListControl>();
    if (!list)
        throw ConvertError("unsupported timing control in `always` block" + atLocation(loc));
    EventList events;
    for (const auto* ev : list->events) {
        if (!ev || ev->kind != ast::TimingControlKind::SignalEvent)
            throw ConvertError("unsupported timing control in sensitivity list" + atLocation(loc));
        events.push_back(&ev->as<ast::SignalEventControl>());
    }
    return events;
}

void ProcessConverter::convertSequential(const ast::Statement& body, bool isAlwaysFF,
                                         const std::string& loc) {
    const auto* timed = body.as_if<ast::TimedStatement>();
    if (!timed)
        throw ConvertError("unsupported unclocked `always` block" + atLocation(loc));
    if (timed->timing.kind == ast::TimingControlKind::ImplicitEvent) {
        if (isAlwaysFF)
            throw ConvertError("always_ff requires an explicit clock edge" + atLocation(loc));
        convertCombinational(timed->stmt, loc); // `always @*`
        return;
    }
    const EventList events = signalEvents(timed->timing, loc);
    const bool levelSensitive = std::ranges::all_of(
        events, [](const auto* ev) { return ev->edge == ast::EdgeKind::None; });
    if (ctx_.clocks().multiClock()) {
        convertMultiClock(timed->stmt, events, loc);
    } else if (levelSensitive && !isAlwaysFF) {
        convertLevelSensitive(timed->stmt, events, loc);
    } else {
        convertClocked(timed->stmt, events, ctx_.locString(timed->timing.sourceRange.start()),
                       loc);
    }
}

ProcessConverter::Edge ProcessConverter::selectClock(const ast::Statement& body, const Edge& a,
                                                     const Edge& b, const std::string& loc,
                                                     AsyncReset& asyncReset) const {
    const ir::SignalId canonA = ctx_.resolveWireAlias(a.sigId);
    const ir::SignalId canonB = ctx_.resolveWireAlias(b.sigId);
    if (canonA == canonB)
        throw ConvertError("conflicting edges on the same clock signal are not supported" +
                           atLocation(loc));

    // The body tests the reset with the polarity of its edge.
    const auto* branchA = resets_.findBranch(body, canonA, !a.isPosEdge);
    const auto* branchB = resets_.findBranch(body, canonB, !b.isPosEdge);
    if (branchB && !branchA) {
        asyncReset = {branchB, b.sigId, b.isPosEdge};
        return a;
    }
    if (branchA && !branchB) {
        asyncReset = {branchA, a.sigId, a.isPosEdge};
        return b;
    }
    const auto reset = ctx_.resetSignal();
    if (reset && (canonA == *reset) != (canonB == *reset))
        return canonA == *reset ? b : a;
    throw ConvertError("multi-event sensitivity list must contain one clock edge and one matching "
                       "asynchronous reset branch (e.g. `@(posedge clk or negedge rst_n)` with "
                       "`if (!rst_n)`)" +
                       atLocation(loc));
}

void ProcessConverter::convertClocked(const ast::Statement& body, const EventList& events,
                                      const std::string& eventLoc, const std::string& loc) {
    if (events.empty() || events.size() > 2) {
        throw ConvertError(
            "sensitivity lists must contain one clock edge or one clock edge plus one async reset "
            "edge" +
            atLocation(loc));
    }
    std::vector<Edge> edges;
    for (const auto* ev : events) {
        Edge edge;
        edge.sigId = ctx_.clocks().validateEdgeEvent(*ev, edge.isPosEdge);
        edges.push_back(edge);
    }
    AsyncReset asyncReset;
    const Edge clock =
        edges.size() == 2 ? selectClock(body, edges[0], edges[1], loc, asyncReset) : edges[0];
    ctx_.clocks().recordUse(clock.sigId, clock.isPosEdge, eventLoc);
    convertRegisters(body, asyncReset, loc);
}

void ProcessConverter::convertMultiClock(const ast::Statement& body, const EventList& events,
                                         const std::string& loc) {
    const ClockTracker::RegionScope region(ctx_.clocks(), /*isProperty=*/false, loc);
    std::vector<ClockEvent> resolved;
    resolved.reserve(events.size());
    for (const auto* ev : events)
        resolved.push_back(ctx_.clocks().resolveEvent(*ev));

    // Reset edges are ordinary events. A reset branch additionally supplies initial values, under
    // the same rules as in single-clock mode, and the values held during an asynchronous reset.
    AsyncReset asyncReset;
    if (resolved.size() >= 2) {
        for (const auto& ev : resolved) {
            if (ev.edge == ClockEvent::Edge::Change)
                continue;
            const bool isPosEdge = ev.edge == ClockEvent::Edge::Pos;
            if (const auto* branch =
                    resets_.findBranch(body, ctx_.resolveWireAlias(ev.sigId), !isPosEdge)) {
                asyncReset = {branch, ev.sigId, isPosEdge};
                break;
            }
        }
    }
    ctx_.clocks().setRegionEvents(std::move(resolved));
    convertRegisters(body, asyncReset, loc);
}

void ProcessConverter::convertRegisters(const ast::Statement& body, const AsyncReset& asyncReset,
                                        const std::string& loc) {
    // Where initial values come from:
    //   1. Explicit `ConvertOptions::reset`: match ONLY that signal and polarity (sync or async).
    //   2. Default (`autoAsyncReset == true`, no explicit override): match unambiguous structural
    //      async reset edges (`@(posedge clk or negedge/posedge R)` + matching top-level `if`),
    //      never guessing by signal name or synchronous-only `if` conditions.
    //   3. Disabled (`autoAsyncReset == false` and no explicit `reset`): no reset init extraction.
    const ast::Statement* initBranch = nullptr;
    if (const auto reset = ctx_.resetSignal())
        initBranch = resets_.findBranch(body, *reset, ctx_.resetActiveLow());
    else if (ctx_.options().autoAsyncReset)
        initBranch = asyncReset.branch;

    if (initBranch) {
        convertBranchUpdates(*initBranch, [&](ir::SignalId id, const ir::ExprPtr& val) {
            ctx_.drivers().bindResetInit(id, val, loc);
        });
    }
    if (asyncReset.branch) {
        const ir::ExprPtr reset = TypeConverter::toBool(ts().ref(asyncReset.sigId));
        const ir::ExprPtr active = asyncReset.activeHigh ? reset : ir::mkNot(reset);
        convertBranchUpdates(*asyncReset.branch, [&](ir::SignalId id, const ir::ExprPtr& val) {
            ctx_.bindAsyncReset(id, active, val);
        });
    }
    executeClocked(body, [&](ir::SignalId id, const ir::ExprPtr& val) {
        ctx_.bindStateNext(id, val, loc);
    });
}

void ProcessConverter::convertBranchUpdates(const ast::Statement& branch, const UpdateFn& bindFn) {
    // Properties inside the branch are dropped here because the full body conversion registers
    // them with the proper path condition.
    const size_t numProps = ts().properties.size();
    executeClocked(branch, bindFn);
    ctx_.truncateProperties(numProps);
}

void ProcessConverter::executeClocked(const ast::Statement& stmt, const UpdateFn& bindFn) {
    Env blocking;
    Env nba;
    const auto region = stmt_.enterRegion(Region::Clocked);
    stmt_.convert(stmt, {blocking, nba, ir::mkTrue(), /*isSequential=*/true});
    // IEEE 1800: NBA overrides blocking at the end of the clock tick; local block variables
    // have no SignalId and are skipped.
    for (const auto& [key, val] : nba) {
        if (auto id = ctx_.findSignal(key))
            bindFn(*id, val);
    }
    for (const auto& [key, val] : blocking) {
        if (nba.contains(key))
            continue;
        if (auto id = ctx_.findSignal(key))
            bindFn(*id, val);
    }
}

} // namespace formalrnm::frontend
