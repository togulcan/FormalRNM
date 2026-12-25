// SPDX-License-Identifier: MIT
#include "clock_tracker.hpp"

#include "clock_alias.hpp"

#include <slang/ast/Expression.h>
#include <slang/ast/TimingControl.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/types/Type.h>

#include <algorithm>
#include <utility>

namespace formalrnm::frontend {

namespace ast = slang::ast;

ir::SignalId ClockTracker::validateEdgeEvent(const ast::SignalEventControl& ev,
                                             bool& isPosEdge) const {
    if (ev.iffCondition != nullptr) {
        throw ConvertError("event control 'iff' clause is not supported" +
                           diag_.at(ev.sourceRange.start()));
    }
    if (ev.edge != ast::EdgeKind::PosEdge && ev.edge != ast::EdgeKind::NegEdge) {
        throw ConvertError(
            "level-sensitive or dual-edge event control is not supported (FormalRNM models a "
            "single synchronous clock edge; use always_comb / always @* for combinational logic)" +
            diag_.at(ev.sourceRange.start()));
    }
    const auto* nv = ev.expr.as_if<ast::ValueExpressionBase>();
    if (!nv) {
        throw ConvertError("complex expression in clock/reset event control is not supported" +
                           diag_.at(ev.sourceRange.start()));
    }
    if (!ev.expr.type->isIntegral() || ev.expr.type->getBitWidth() != 1) {
        throw ConvertError("clock/reset event signal must be a 1-bit integral signal: '" +
                           std::string(nv->symbol.name) + "'" +
                           diag_.at(ev.sourceRange.start()));
    }
    auto id = symbols_.find(&nv->symbol);
    if (!id) {
        throw ConvertError("unknown signal in clock/reset event control: '" +
                           std::string(nv->symbol.name) + "'" +
                           diag_.at(ev.sourceRange.start()));
    }
    isPosEdge = (ev.edge == ast::EdgeKind::PosEdge);
    return *id;
}

void ClockTracker::recordUse(ir::SignalId sigId, bool isPosEdge, std::string location) {
    if (multiClock_)
        return;
    uses_.push_back({sigId, isPosEdge, std::move(location)});
}

void ClockTracker::finalizeGlobalClock() {
    const auto isGenerated = [&](ir::SignalId id) {
        return std::ranges::any_of(generated_, [&](const auto& g) { return g.sigId == id; });
    };
    std::optional<ir::SignalId> globalClock;
    bool globalPosEdge = true;
    std::string firstLoc;

    auto edgeName = [](bool pos) -> const char* { return pos ? "posedge" : "negedge"; };

    for (const auto& use : uses_) {
        ir::SignalId canon = resolveWireAlias(ts_, use.sigId);
        const auto& canonSig = ts_.signals.at(canon);
        if (canonSig.kind == ir::SignalKind::Input && !canonSig.isTopPort && !isGenerated(canon)) {
            throw ConvertError("clock '" + canonSig.name + "'" + atLocation(use.location) +
                               " is an undriven internal signal; the clock must be a top-level "
                               "input port");
        }
        if (canonSig.kind != ir::SignalKind::Input) {
            throw ConvertError(
                "derived or internally driven clock '" + canonSig.name + "'" +
                atLocation(use.location) +
                " is not supported; FormalRNM models a single top-level synchronous clock "
                "(use --multiclock for event-driven triggers like @(posedge comp_out))");
        }

        if (!globalClock) {
            globalClock = canon;
            globalPosEdge = use.isPosEdge;
            firstLoc = use.location;
        } else if (*globalClock != canon || globalPosEdge != use.isPosEdge) {
            const auto& firstSig = ts_.signals.at(*globalClock);
            throw ConvertError(
                "multiple clock domains or mixed clock edges are not supported: '@(" +
                std::string(edgeName(globalPosEdge)) + " " + firstSig.name + ")'" +
                atLocation(firstLoc) + " vs '@(" + std::string(edgeName(use.isPosEdge)) +
                " " + canonSig.name + ")'" + atLocation(use.location) +
                "; use --multiclock to model them");
        }
    }
    for (const auto& clock : generated_) {
        if (clock.sigId != globalClock) {
            throw ConvertError("'" + ts_.signals.at(clock.sigId).name + "'" +
                               atLocation(clock.location) +
                               " is generated with delays but is not the clock of the design; use "
                               "--multiclock to model its waveform");
        }
    }
    if (globalClock) {
        ts_.signals.at(*globalClock).clockEdge =
            globalPosEdge ? ir::ClockEdge::Pos : ir::ClockEdge::Neg;
    }
}

ClockTracker::RegionScope::RegionScope(ClockTracker& clocks, bool isProperty,
                                       std::string location) :
    clocks_(clocks), prev_(clocks.current_) {
    if (!clocks.multiClock_)
        return;
    ClockRegion region;
    region.isProperty = isProperty;
    region.location = std::move(location);
    clocks.regions_.push_back(std::move(region));
    clocks.parents_.push_back(prev_);
    clocks.current_ = clocks.regions_.size() - 1;
}

ClockEvent ClockTracker::resolveEvent(const ast::SignalEventControl& ev) const {
    const std::string at = diag_.at(ev.sourceRange.start());
    if (ev.iffCondition != nullptr)
        throw ConvertError("event control 'iff' clause is not supported" + at);
    const auto* nv = ev.expr.as_if<ast::ValueExpressionBase>();
    if (!nv)
        throw ConvertError("complex expression in event control is not supported (assign it to a "
                           "signal first)" + at);
    const auto id = symbols_.find(&nv->symbol);
    if (!id)
        throw ConvertError("unsupported signal in event control: '" + std::string(nv->symbol.name) +
                           "'" + at);
    const auto& sort = ts_.signals[*id].sort;
    const bool isBit = sort.isBV() && sort.width == 1;
    switch (ev.edge) {
        case ast::EdgeKind::PosEdge:
        case ast::EdgeKind::NegEdge:
            if (!isBit)
                throw ConvertError("posedge/negedge requires a 1-bit signal: '" +
                                   std::string(nv->symbol.name) + "'" + at);
            return {*id, ev.edge == ast::EdgeKind::PosEdge ? ClockEvent::Edge::Pos
                                                           : ClockEvent::Edge::Neg};
        case ast::EdgeKind::BothEdges:
            if (!isBit)
                throw ConvertError("edge event requires a 1-bit signal: '" +
                                   std::string(nv->symbol.name) + "'" + at);
            return {*id, ClockEvent::Edge::Change};
        case ast::EdgeKind::None: break;
    }
    return {*id, ClockEvent::Edge::Change, /*atStart=*/true};
}

void ClockTracker::setRegionEvents(std::vector<ClockEvent> events) {
    if (auto* region = currentRegion())
        region->events = std::move(events);
}

void ClockTracker::inheritRegionEvents() {
    auto* region = currentRegion();
    if (!region || !region->events.empty())
        return;
    if (const auto parent = parents_[*current_]; parent)
        region->events = regions_[*parent].events;
    if (region->events.empty()) {
        throw ConvertError("concurrent assertion" + atLocation(region->location) +
                           " needs an explicit clock in multi-clock mode");
    }
}

void ClockTracker::truncateProperties(size_t count) {
    for (auto& region : regions_)
        std::erase_if(region.properties, [&](size_t idx) { return idx >= count; });
}

void ClockTracker::recordRegionEvent(const ast::TimingControl& timing) {
    if (timing.kind != ast::TimingControlKind::SignalEvent) {
        throw ConvertError("unsupported clocking event (expected a single event)" +
                           diag_.at(timing.sourceRange.start()));
    }
    ClockEvent ev = resolveEvent(timing.as<ast::SignalEventControl>());
    ev.sigId = resolveWireAlias(ts_, ev.sigId);
    auto* region = currentRegion();
    if (!region)
        throw ConvertError("clocking event outside a clocked block or assertion" +
                           diag_.at(timing.sourceRange.start()));
    if (region->events.empty() && region->isProperty) {
        region->events = {ev};
        return;
    }
    std::vector<ClockEvent> have = region->events;
    for (auto& h : have)
        h.sigId = resolveWireAlias(ts_, h.sigId);
    if (have != std::vector<ClockEvent>{ev}) {
        throw ConvertError("assertions and sampled value functions with more than one clock "
                           "are not supported" +
                           diag_.at(timing.sourceRange.start()));
    }
}

void ClockTracker::recordClockingEvent(const ast::TimingControl& timing) {
    if (multiClock_) {
        recordRegionEvent(timing);
        return;
    }
    if (timing.kind != ast::TimingControlKind::SignalEvent) {
        throw ConvertError("unsupported clocking event (expected single posedge/negedge clock)" +
                           diag_.at(timing.sourceRange.start()));
    }
    bool isPosEdge = true;
    ir::SignalId sigId =
        validateEdgeEvent(timing.as<ast::SignalEventControl>(), isPosEdge);
    recordUse(sigId, isPosEdge, diag_.locString(timing.sourceRange.start()));
}

} // namespace formalrnm::frontend
