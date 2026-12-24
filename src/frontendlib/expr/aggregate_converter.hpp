// SPDX-License-Identifier: MIT
//
// Expressions whose value has several leaves: unpacked structs and arrays.
#pragma once

#include "dynamic_index.hpp"
#include "env.hpp"
#include "expr_component.hpp"
#include "net_drivers.hpp"
#include "path_resolver.hpp"

namespace slang::ast {
class AssignmentPatternExpressionBase;
class ConditionalExpression;
class ElementSelectExpression;
class Expression;
} // namespace slang::ast

namespace formalrnm::frontend {

class AggregateConverter : public ExprComponent {
public:
    AggregateConverter(ConvertContext& ctx, ExprConverter& expr, DynamicIndex& dynamicIndex,
                       PathResolver& paths) :
        ExprComponent(ctx, expr), dynamicIndex_(dynamicIndex), paths_(paths) {}

    /// The leaves of `expr` in the order of `TypeConverter::flattenLeaves`. A scalar has one leaf
    /// with an empty path.
    LeafValueList convert(const slang::ast::Expression& expr, const Env& env);
    /// An element of a packed or unpacked array whose index is computed at run time.
    LeafValueList convertDynamicElement(const slang::ast::ElementSelectExpression& sel,
                                        const Env& env);
    /// The leaves of `base` that lie below its member or element `step`, relative to it.
    LeafValueList convertChild(const slang::ast::Expression& base, const PathStep& step,
                               const Env& env);

private:
    LeafValueList convertConditional(const slang::ast::ConditionalExpression& expr,
                                     const Env& env);
    LeafValueList convertPattern(const slang::ast::AssignmentPatternExpressionBase& pattern,
                                 const Env& env);
    LeafValueList convertVariable(const slang::ast::Expression& expr, const Env& env);

    DynamicIndex& dynamicIndex_;
    PathResolver& paths_;
};

} // namespace formalrnm::frontend
