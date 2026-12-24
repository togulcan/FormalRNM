// SPDX-License-Identifier: MIT
#include "transition_system.hpp"

#include <stdexcept>
#include <utility>

namespace formalrnm::ir {

SignalId TransitionSystem::addSignal(Signal s) {
    auto id = static_cast<SignalId>(signals.size());
    byName.emplace(s.name, id);
    signals.push_back(std::move(s));
    return id;
}

std::optional<SignalId> TransitionSystem::find(const std::string& name) const {
    if (auto it = byName.find(name); it != byName.end())
        return it->second;
    return std::nullopt;
}

std::vector<const Property*> TransitionSystem::filter(Property::Kind k) const {
    std::vector<const Property*> out;
    for (const auto& p : properties) {
        if (p.kind == k)
            out.push_back(&p);
    }
    return out;
}

std::vector<const Property*> TransitionSystem::checkables() const {
    std::vector<const Property*> out;
    for (const auto& p : properties) {
        if (p.kind == Property::Kind::Assert || p.kind == Property::Kind::Cover)
            out.push_back(&p);
    }
    return out;
}

std::vector<const Property*> TransitionSystem::selectCheckables(
    const std::optional<std::string>& name) const {
    auto all = checkables();
    if (!name)
        return all;
    auto out = selectByPropertyName(all, *name, [](const Property* p) { return p->name; });
    if (out.empty())
        throw std::runtime_error("property not found: '" + *name + "'");
    return out;
}

TransitionSystem TransitionSystem::withoutContents() const {
    TransitionSystem out;
    out.top = top;
    out.warnings = warnings;
    out.eventDriven = eventDriven;
    out.floatingPoint = floatingPoint;
    return out;
}

bool TransitionSystem::hasState() const {
    for (const auto& sig : signals) {
        if (sig.kind == SignalKind::State)
            return true;
    }
    return false;
}

} // namespace formalrnm::ir
