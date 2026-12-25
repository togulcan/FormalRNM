// SPDX-License-Identifier: MIT
#include "float_replay.hpp"

#include "coi.hpp"
#include "definition_order.hpp"
#include "expr_visitor.hpp"
#include "float_evaluator.hpp"
#include "rational.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace formalrnm {

using replay::FloatEvaluator;
using replay::Value;

namespace {

bool usesReals(const ir::TransitionSystem& ts) {
    ir::VisitedSet visited;
    bool found = false;
    auto look = [&](const ir::ExprPtr& e) {
        found = found || ir::anyNode(e, visited, [](const ir::Expr& n) { return n.sort.isReal(); });
    };
    for (const auto& sig : ts.signals)
        sig.forEachExpr(look);
    for (const auto& prop : ts.properties)
        prop.forEachExpr(look);
    return found;
}

const ir::Property* findProperty(const ir::TransitionSystem& ts, const PropertyResult& result) {
    const auto it = std::ranges::find_if(ts.properties, [&](const ir::Property& p) {
        return p.kind == result.kind && p.name == result.name;
    });
    return it != ts.properties.end() ? &*it : nullptr;
}

Value fromTrace(const TraceValue& v) {
    if (v.isUnknown())
        return {};
    if (v.isReal()) {
        const auto real = v.isIrrational() ? v.approx : ir::parseDouble(v.rational);
        return real && std::isfinite(*real) ? Value(*real) : Value();
    }
    std::vector<bool> bits(v.bits.size());
    for (size_t i = 0; i < bits.size(); ++i)
        bits[i] = v.bits[bits.size() - 1 - i] == '1'; // the trace has the MSB first
    return bits;
}

/// Runs the part of a design that one property depends on.
class Simulation {
public:
    Simulation(const ir::TransitionSystem& source, const ir::TransitionSystem& proven,
               const ir::Property& prop, const Counterexample& trace) :
        ts_(source), prop_(prop), trace_(trace), inCone_(coneOfInfluence(source, {&prop})),
        traceId_(source.signals.size()), values_(source.signals.size()) {
        for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
            const auto found = inCone_[id] ? proven.find(ts_.signals[id].name) : std::nullopt;
            if (found && proven.signals[*found].sort == ts_.signals[id].sort)
                traceId_[id] = found;
        }
    }

    /// Whether the assertion fails, or the cover is hit, in any cycle of the trace.
    FloatReplay run() {
        bool undecided = false;
        for (size_t t = 0; t < trace_.cycles.size(); ++t) {
            FloatEvaluator evaluator(values_);
            settle(evaluator, trace_.cycles[t], /*first=*/t == 0);
            const auto hit = targetReached(evaluator);
            if (hit == true)
                return FloatReplay::Reproduced;
            undecided = undecided || !hit;
            if (t + 1 < trace_.cycles.size())
                step(evaluator);
        }
        return undecided ? FloatReplay::NotRun : FloatReplay::NotReproduced;
    }

private:
    /// The expression for a signal in terms of other signals of the same cycle, if it has one.
    ir::ExprPtr definition(ir::SignalId id, bool first) const {
        const ir::Signal& sig = ts_.signals[id];
        if (!inCone_[id])
            return nullptr;
        if (sig.kind == ir::SignalKind::Wire)
            return sig.def;
        return first && sig.kind == ir::SignalKind::State ? sig.init : nullptr;
    }

    const std::vector<ir::SignalId>& order(bool first) {
        auto& cached = first ? firstOrder_ : laterOrder_;
        if (!cached) {
            std::vector<ir::ExprPtr> definitions(ts_.signals.size());
            for (ir::SignalId id = 0; id < definitions.size(); ++id)
                definitions[id] = definition(id, first);
            cached = ir::orderDefinitions(definitions).acyclic;
        }
        return *cached;
    }

    /// Computes the values of one cycle. Registers already have theirs, except in the first one.
    void settle(FloatEvaluator& evaluator, const TraceCycle& row, bool first) {
        for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
            const bool computed = definition(id, first) != nullptr;
            const bool isRegister = ts_.signals[id].kind == ir::SignalKind::State;
            if (!inCone_[id] || (isRegister && !first))
                continue;
            const auto source = traceId_[id];
            values_[id] = !computed && source && *source < row.values.size()
                              ? fromTrace(row.values[*source])
                              : Value();
        }
        for (const ir::SignalId id : order(first))
            values_[id] = evaluator.eval(definition(id, first));
    }

    void step(FloatEvaluator& evaluator) {
        std::vector<std::pair<ir::SignalId, Value>> next;
        for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
            const ir::Signal& sig = ts_.signals[id];
            if (inCone_[id] && sig.kind == ir::SignalKind::State && sig.next)
                next.emplace_back(id, evaluator.eval(sig.next));
        }
        for (auto& [id, value] : next)
            values_[id] = std::move(value);
    }

    std::optional<bool> targetReached(FloatEvaluator& evaluator) const {
        auto holds = [&](const ir::ExprPtr& e) -> std::optional<bool> {
            return e ? replay::truth(evaluator.eval(e)) : true;
        };
        const auto enabled = holds(prop_.enable);
        if (enabled == false)
            return false;
        auto cond = holds(prop_.cond);
        if (prop_.kind != ir::Property::Kind::Cover) {
            if (cond)
                cond = !*cond;
        } else if (const auto antecedent = holds(prop_.antecedent); antecedent != true) {
            cond = antecedent == false || cond == false ? std::optional(false) : std::nullopt;
        }
        return cond == true && !enabled ? std::nullopt : cond;
    }

    const ir::TransitionSystem& ts_;
    const ir::Property& prop_;
    const Counterexample& trace_;
    std::vector<bool> inCone_;
    std::vector<std::optional<ir::SignalId>> traceId_; ///< Ids of the same signals in the trace.
    std::vector<Value> values_;
    std::optional<std::vector<ir::SignalId>> firstOrder_;
    std::optional<std::vector<ir::SignalId>> laterOrder_;
};

} // namespace

bool needsFloatReplay(const ir::TransitionSystem& ts, const CheckReport& report) {
    return std::ranges::any_of(report.results, [](const auto& r) { return r.cex.has_value(); }) &&
           usesReals(ts);
}

FloatReplay FloatReplayer::replay(const ir::Property& prop, const Counterexample& trace) const {
    return Simulation(source_, proven_, prop, trace).run();
}

void FloatReplayer::annotate(CheckReport& report) const {
    for (auto& result : report.results) {
        const ir::Property* prop = result.cex ? findProperty(source_, result) : nullptr;
        if (!prop)
            continue;
        result.cex->floatReplay = replay(*prop, *result.cex);
        if (result.cex->floatReplay == FloatReplay::NotReproduced) {
            // Solvers prefer values on the boundary, so the property may fail clearly elsewhere.
            report.warnings.push_back(
                result.name + ": with 64-bit floating-point numbers, as in a simulator, this trace "
                              "does not " +
                (result.isCover() ? "reach the cover" : "violate the assertion") +
                " because of rounding; other traces still may");
        }
    }
}

} // namespace formalrnm
