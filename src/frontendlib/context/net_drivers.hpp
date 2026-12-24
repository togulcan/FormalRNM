// SPDX-License-Identifier: MIT
//
// Nets with several drivers, and `inout` ports that connect nets across the hierarchy.
#pragma once

#include "env.hpp"

#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::ast {
class Type;
} // namespace slang::ast

namespace formalrnm::frontend {

/// The values of an aggregate's leaves, in declaration order.

class NetDrivers {
public:
    /// All drivers of one net (or net array element).
    struct Group {
        EnvKey canonicalTarget;
        const slang::ast::Type* valueType = nullptr;
        std::vector<LeafValueList> drivers;
    };

    /// Records that a child's `inout` port is another name for `parentTarget`.
    void addInOutAlias(const slang::ast::Symbol* childPortSym, const EnvKey& parentTarget);
    /// The net at the top of a chain of `inout` connections.
    EnvKey resolveInOutAlias(const slang::ast::Symbol* sym, const AggregatePath& path) const;
    const std::vector<std::pair<const slang::ast::Symbol*, EnvKey>>& inOutAliases() const {
        return aliasList_;
    }

    void addDriver(const EnvKey& canonicalTarget, const slang::ast::Type& valueType,
                   LeafValueList values);
    const std::vector<Group>& groups() const { return groups_; }

private:
    std::unordered_map<const slang::ast::Symbol*, EnvKey> aliases_;
    std::vector<std::pair<const slang::ast::Symbol*, EnvKey>> aliasList_;
    std::unordered_map<EnvKey, size_t, EnvKeyHash> groupIndex_;
    std::vector<Group> groups_;
};

} // namespace formalrnm::frontend
