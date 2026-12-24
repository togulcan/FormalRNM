// SPDX-License-Identifier: MIT
//
// Resolves expressions that denote (a part of) a variable: `s.a[2].b[7:4]`.
#pragma once

#include "dynamic_index.hpp"
#include "env.hpp"
#include "expr_component.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace slang::ast {
class ElementSelectExpression;
class Expression;
class MemberAccessExpression;
class RangeSelectExpression;
class Symbol;
} // namespace slang::ast

namespace formalrnm::frontend {

/// A symbol / unpacked-member / unpacked-element / packed-slice chain.
struct ResolvedPath {
    const slang::ast::Symbol* root = nullptr;
    AggregatePath unpackedPath; ///< Empty for scalars; structured field/index steps.
    bool hasSlice = false;
    uint32_t hi = 0;
    uint32_t lo = 0;

    EnvKey key() const { return {root, unpackedPath}; }
    /// Selects bits [offset +: width] of the bits selected so far.
    void narrow(uint32_t offset, uint32_t width);
};

/// One non-concatenation target of an assignment and the value it receives.
struct TargetPart {
    const slang::ast::Expression* expr = nullptr;
    ResolvedPath path;
    ir::ExprPtr value;
};

/// One element that an assignment target with indices computed at run time may denote.
struct DynamicTarget {
    ir::ExprPtr cond; ///< Holds if this element is the one selected.
    ResolvedPath path;
    uint32_t skip = 0; ///< Low bits of the assigned value that fall below the variable.
};

class PathResolver : public ExprComponent {
public:
    PathResolver(ConvertContext& ctx, ExprConverter& expr, DynamicIndex& dynamicIndex) :
        ExprComponent(ctx, expr), dynamicIndex_(dynamicIndex) {}

    /// Returns nullopt if `expr` is no variable or has an index that is not constant.
    std::optional<ResolvedPath> tryResolve(const slang::ast::Expression& expr, const Env& env);
    ResolvedPath resolve(const slang::ast::Expression& expr, const Env& env);
    /// Splits `{a, b[3:0], {c, d}} = rhs` into its parts, most significant first; any other
    /// target yields a single part. All paths are resolved before anything is written.
    std::vector<TargetPart> splitTarget(const slang::ast::Expression& lhs, const ir::ExprPtr& rhs,
                                        const Env& env);
    /// All elements that `lhs` may denote, with mutually exclusive conditions. If none holds,
    /// an index is out of range and the assignment has no effect.
    std::vector<DynamicTarget> dynamicTargets(const slang::ast::Expression& lhs, const Env& env);

    /// The bits {hi, lo} that a range select with constant bounds denotes.
    std::pair<uint32_t, uint32_t> evalRangeBounds(const slang::ast::RangeSelectExpression& sel,
                                                  const Env& env);

private:
    std::optional<ResolvedPath> resolveMember(const slang::ast::MemberAccessExpression& mem,
                                              const Env& env);
    std::optional<ResolvedPath> resolveElement(const slang::ast::ElementSelectExpression& sel,
                                               const Env& env);
    std::optional<ResolvedPath> resolveRange(const slang::ast::RangeSelectExpression& sel,
                                             const Env& env);

    std::vector<DynamicTarget> memberTargets(const slang::ast::MemberAccessExpression& mem,
                                             const Env& env);
    std::vector<DynamicTarget> elementTargets(const slang::ast::ElementSelectExpression& sel,
                                              const Env& env);
    std::vector<DynamicTarget> rangeTargets(const slang::ast::RangeSelectExpression& sel,
                                            const Env& env);

    DynamicIndex& dynamicIndex_;
};

} // namespace formalrnm::frontend
