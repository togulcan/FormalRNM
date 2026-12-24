// SPDX-License-Identifier: MIT
//
// Formal property descriptors (assertions, assumptions, and covers) for the IR.
#pragma once

#include "expr.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace formalrnm::ir {

struct Property {
    enum class Kind : uint8_t { Assert, Assume, Cover };

    Kind kind = Kind::Assert;
    /// Unique hierarchical name: `u_ch.g[1].p_x`. Properties that share a label within one
    /// scope are told apart by a suffix: `p_x`, `p_x#2`, ...
    std::string name;
    ExprPtr cond;       ///< Must hold for Assert/Assume, or be hit for Cover (1-bit).
    ExprPtr enable;     ///< Property only checked/applied when enable holds (1-bit).
    ExprPtr antecedent; ///< Optional trigger antecedent from top-level `|->` / `->` (1-bit).
    std::string location;
    bool concurrent = false;

    /// Calls `fn` on each expression of the property; expressions that are absent are skipped.
    template <typename Fn>
    void forEachExpr(Fn&& fn) {
        visitExprs(*this, fn);
    }
    template <typename Fn>
    void forEachExpr(Fn&& fn) const {
        visitExprs(*this, fn);
    }

private:
    template <typename Self, typename Fn>
    static void visitExprs(Self& self, Fn&& fn) {
        for (auto* e : {&self.enable, &self.antecedent, &self.cond}) {
            if (*e)
                fn(*e);
        }
    }
};

inline const char* toString(Property::Kind k) {
    switch (k) {
        case Property::Kind::Assert: return "assert";
        case Property::Kind::Assume: return "assume";
        case Property::Kind::Cover: return "cover";
    }
    return "?";
}

/// How well a property name given by the user fits the full hierarchical name.
enum class NameMatch : uint8_t {
    None,
    Label, ///< Only the label below some instance path: `p_x` for `u0.p_x`.
    Exact, ///< The full name, with or without its `#N` suffix.
};

inline NameMatch matchPropertyName(std::string_view full, std::string_view query) {
    const std::string_view base = full.substr(0, full.rfind('#'));
    if (full == query || base == query)
        return NameMatch::Exact;
    if (!query.empty() && base.size() > query.size() && base.ends_with(query) &&
        base[base.size() - query.size() - 1] == '.')
        return NameMatch::Label;
    return NameMatch::None;
}

/// Selects every item that `query` refers to: full names win over labels, and a label selects
/// all instances that contain it, so that none is left out silently.
template <typename T, typename NameOf>
std::vector<T> selectByPropertyName(const std::vector<T>& items, std::string_view query,
                                    NameOf&& nameOf) {
    std::vector<T> exact;
    std::vector<T> byLabel;
    for (const auto& item : items) {
        switch (matchPropertyName(nameOf(item), query)) {
            case NameMatch::Exact: exact.push_back(item); break;
            case NameMatch::Label: byLabel.push_back(item); break;
            case NameMatch::None: break;
        }
    }
    return exact.empty() ? byLabel : exact;
}

} // namespace formalrnm::ir
