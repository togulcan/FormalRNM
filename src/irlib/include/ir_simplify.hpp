// SPDX-License-Identifier: MIT
//
// Hash-consing expression interner and algebraic/width IR simplifier pass.
#pragma once

#include "expr.hpp"
#include "transition_system.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace formalrnm::ir {

/// Overflow-safe exact 64-bit reduced rational (`den > 0`, `gcd(|num|, den) == 1`).
struct SmallRat {
    int64_t num = 0;
    int64_t den = 1;
};

std::optional<SmallRat> parseSmallReal(std::string_view text);
std::string formatSmallRat(SmallRat r);
std::optional<SmallRat> negSmallRat(SmallRat a);
std::optional<SmallRat> addSmallRat(SmallRat a, SmallRat b);
std::optional<SmallRat> subSmallRat(SmallRat a, SmallRat b);
std::optional<SmallRat> mulSmallRat(SmallRat a, SmallRat b);
std::optional<SmallRat> divSmallRat(SmallRat a, SmallRat b);
std::optional<int> cmpSmallRat(SmallRat a, SmallRat b);

/// Canonical unique-table interner for IR expressions.
/// Structurally identical subexpressions share a single `ExprPtr` instance,
/// enabling O(1) structural equality and maximizing memoization hits in COI
/// pruning and SMT encoding.
class ExprInterner {
public:
    /// Recursively interns `e` and all of its children.
    ExprPtr intern(const ExprPtr& e);

    /// Constructs (or retrieves the canonical existing instance of) a node whose
    /// `args` are already interned.
    ExprPtr make(Op op, Sort sort, std::vector<ExprPtr> args = {}, Expr::Payload payload = {});

    ExprPtr makeBV(std::vector<bool> bitsLsbFirst, bool isSigned = false);
    ExprPtr makeBV(uint64_t value, uint32_t width, bool isSigned = false);
    ExprPtr makeReal(std::string text);
    ExprPtr makeVar(SignalId id, Sort sort);
    ExprPtr makeExtract(ExprPtr a, uint32_t hi, uint32_t lo);

    size_t uniqueCount() const { return table_.size(); }

private:
    struct NodeKey {
        Op op;
        Sort sort;
        Expr::Payload payload;
        std::vector<const Expr*> args;

        bool operator==(const NodeKey&) const = default;
    };

    struct NodeKeyHash {
        size_t operator()(const NodeKey& k) const noexcept;
    };

    std::unordered_map<NodeKey, ExprPtr, NodeKeyHash> table_;
    std::unordered_map<const Expr*, ExprPtr> visited_;
};

/// Bottom-up constant folding, redundant extension/width-noise elimination,
/// algebraic simplification, and full hash-consing over a `TransitionSystem`.
class IrSimplifier {
public:
    ExprPtr simplify(const ExprPtr& e);
    void simplify(TransitionSystem& ts);

    const ExprInterner& interner() const { return interner_; }

private:
    ExprPtr simplifyNode(Op op, Sort sort, const std::vector<ExprPtr>& args,
                         const Expr::Payload& payload = {});
    ExprPtr narrowBV(const ExprPtr& e, Sort targetSort);
    ExprPtr simplifyResize(Op op, Sort targetSort, const ExprPtr& src);
    ExprPtr simplifyExtract(const ExprPtr& src, uint32_t hi, uint32_t lo);
    ExprPtr simplifyCompare(Op op, const ExprPtr& lhs, const ExprPtr& rhs);
    ExprPtr pruneNestedIte(const ExprPtr& e, const ExprPtr& cond, bool assumedVal, int depthLimit);

    ExprInterner interner_;
    std::unordered_map<const Expr*, ExprPtr> cache_;
};

/// Simplifies and hash-conses all expressions in `ts` in place.
void simplify(TransitionSystem& ts);

/// Removes every signal with `keep[id] == false` and renumbers the others in order. Nothing that
/// is kept may refer to a removed signal.
void keepSignals(TransitionSystem& ts, const std::vector<bool>& keep);

} // namespace formalrnm::ir
