// SPDX-License-Identifier: MIT
//
// Transition system container holding signals, properties, and diagnostics.
#pragma once

#include "expr.hpp"
#include "property.hpp"
#include "signal.hpp"

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace formalrnm::ir {

struct TransitionSystem {
    std::string top;
    std::vector<Signal> signals;
    std::vector<Property> properties;
    std::vector<std::string> warnings;
    // Multi-clock mode: state changes only in reaction to input changes, so a cycle in which no
    // input changes is redundant and engines may skip it.
    bool eventDriven = false;
    /// Real operations are those of the source, on 64-bit floating-point numbers. Such a system
    /// serves to replay traces and must not be proven, since the solver computes exactly.
    bool floatingPoint = false;

    /// What one step of a trace is called in messages.
    const char* stepName() const { return eventDriven ? "tick" : "cycle"; }

    SignalId addSignal(Signal s);
    std::optional<SignalId> find(const std::string& name) const;
    ExprPtr ref(SignalId id) const { return mkVar(id, signals.at(id).sort); }

    std::vector<const Property*> asserts() const { return filter(Property::Kind::Assert); }
    std::vector<const Property*> assumes() const { return filter(Property::Kind::Assume); }
    std::vector<const Property*> covers() const { return filter(Property::Kind::Cover); }
    std::vector<const Property*> checkables() const;
    /// The asserts and covers that `name` refers to (see `matchPropertyName`), or all of them.
    /// Throws std::runtime_error if a name is given but nothing matches.
    std::vector<const Property*> selectCheckables(const std::optional<std::string>& name) const;
    bool hasState() const;

    /// Calls `fn` on every expression of every signal and property.
    template <typename Fn>
    void forEachExpr(Fn&& fn) {
        for (auto& sig : signals)
            sig.forEachExpr(fn);
        for (auto& prop : properties)
            prop.forEachExpr(fn);
    }

    /// A copy without signals and properties. Passes that rebuild a system start from it, so that
    /// attributes added to this struct are not lost on the way.
    TransitionSystem withoutContents() const;

private:
    std::unordered_map<std::string, SignalId> byName;

    std::vector<const Property*> filter(Property::Kind k) const;
};

} // namespace formalrnm::ir
