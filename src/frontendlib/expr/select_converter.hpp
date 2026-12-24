// SPDX-License-Identifier: MIT
//
// Scalar results of element, range, and member selects.
#pragma once

#include "aggregate_converter.hpp"
#include "dynamic_index.hpp"
#include "env.hpp"
#include "expr_component.hpp"
#include "path_resolver.hpp"

namespace slang::ast {
class ElementSelectExpression;
class Expression;
class MemberAccessExpression;
class RangeSelectExpression;
class Type;
} // namespace slang::ast

namespace formalrnm::frontend {

class SelectConverter : public ExprComponent {
public:
    SelectConverter(ConvertContext& ctx, ExprConverter& expr, DynamicIndex& dynamicIndex,
                    PathResolver& paths, AggregateConverter& aggregates) :
        ExprComponent(ctx, expr), dynamicIndex_(dynamicIndex), paths_(paths),
        aggregates_(aggregates) {}

    ir::ExprPtr convertElement(const slang::ast::ElementSelectExpression& sel, const Env& env);
    ir::ExprPtr convertRange(const slang::ast::RangeSelectExpression& sel, const Env& env);
    ir::ExprPtr convertMember(const slang::ast::MemberAccessExpression& mem, const Env& env);

private:
    /// Bits [lo +: width] of a packed value, with the type of the selected element.
    ir::ExprPtr extract(const slang::ast::Expression& value, uint32_t lo,
                        const slang::ast::Type& type, const Env& env);
    ir::ExprPtr convertDynamicRange(const slang::ast::RangeSelectExpression& sel, const Env& env);

    DynamicIndex& dynamicIndex_;
    PathResolver& paths_;
    AggregateConverter& aggregates_;
};

} // namespace formalrnm::frontend
