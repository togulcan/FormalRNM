// SPDX-License-Identifier: MIT
//
// The values of variables at one point of procedural code.
#pragma once

#include "aggregate_path.hpp"
#include "expr.hpp"

#include <cstddef>
#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::ast {
class Symbol;
} // namespace slang::ast

namespace formalrnm::frontend {

/// Identifies a scalar variable, or one leaf of an aggregate variable.
struct EnvKey {
    const slang::ast::Symbol* root = nullptr;
    AggregatePath path; ///< Empty for scalars; structured field/index steps for aggregates.

    bool operator==(const EnvKey&) const = default;
};

struct EnvKeyHash {
    size_t operator()(const EnvKey& k) const noexcept {
        size_t h1 = std::hash<const slang::ast::Symbol*>{}(k.root);
        size_t h2 = AggregatePathHash{}(k.path);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
};

/// Maps variables to their current values. Iteration follows the order of first assignment: keys
/// contain addresses, so the order of a plain hash map would differ from run to run, and with it
/// the names and numbers of generated signals.
class Env {
public:
    using Entry = std::pair<EnvKey, ir::ExprPtr>;
    using iterator = std::vector<Entry>::iterator;
    using const_iterator = std::vector<Entry>::const_iterator;

    iterator begin() { return entries_.begin(); }
    iterator end() { return entries_.end(); }
    const_iterator begin() const { return entries_.begin(); }
    const_iterator end() const { return entries_.end(); }
    bool empty() const { return entries_.empty(); }

    bool contains(const EnvKey& key) const { return index_.contains(key); }

    const ir::ExprPtr& at(const EnvKey& key) const { return entries_[index_.at(key)].second; }

    iterator find(const EnvKey& key) {
        const auto it = index_.find(key);
        return it == index_.end() ? end() : begin() + static_cast<std::ptrdiff_t>(it->second);
    }
    const_iterator find(const EnvKey& key) const {
        const auto it = index_.find(key);
        return it == index_.end() ? end() : begin() + static_cast<std::ptrdiff_t>(it->second);
    }

    ir::ExprPtr& operator[](const EnvKey& key) {
        const auto [it, inserted] = index_.try_emplace(key, entries_.size());
        if (inserted)
            entries_.emplace_back(key, nullptr);
        return entries_[it->second].second;
    }

    /// Takes linear time; only needed when a loop variable goes out of scope.
    void erase(const EnvKey& key) {
        const auto it = index_.find(key);
        if (it == index_.end())
            return;
        const size_t pos = it->second;
        index_.erase(it);
        entries_.erase(begin() + static_cast<std::ptrdiff_t>(pos));
        for (size_t i = pos; i < entries_.size(); ++i)
            index_[entries_[i].first] = i;
    }

private:
    std::vector<Entry> entries_;
    std::unordered_map<EnvKey, size_t, EnvKeyHash> index_;
};

/// The leaves of one value, each with its path below the root of the value.
using LeafValueList = std::vector<std::pair<AggregatePath, ir::ExprPtr>>;

} // namespace formalrnm::frontend
