// SPDX-License-Identifier: MIT
#include "net_drivers.hpp"

#include <cstdint>

namespace formalrnm::frontend {

namespace ast = slang::ast;

void NetDrivers::addInOutAlias(const ast::Symbol* childPortSym, const EnvKey& parentTarget) {
    EnvKey canonical = resolveInOutAlias(parentTarget.root, parentTarget.path);
    aliases_[childPortSym] = canonical;
    aliasList_.emplace_back(childPortSym, std::move(canonical));
}

EnvKey NetDrivers::resolveInOutAlias(const ast::Symbol* sym, const AggregatePath& path) const {
    EnvKey cur{sym, path};
    // Guard against cyclic aliases with a small hop cap.
    for (uint32_t hop = 0; hop < 64; ++hop) {
        auto it = aliases_.find(cur.root);
        if (it == aliases_.end())
            break;
        cur.root = it->second.root;
        cur.path = it->second.path.concat(cur.path);
    }
    return cur;
}

void NetDrivers::addDriver(const EnvKey& canonicalTarget, const ast::Type& valueType,
                           LeafValueList values) {
    const auto [it, isNew] = groupIndex_.try_emplace(canonicalTarget, groups_.size());
    if (isNew)
        groups_.push_back({canonicalTarget, &valueType, {}});
    groups_[it->second].drivers.push_back(std::move(values));
}

} // namespace formalrnm::frontend
