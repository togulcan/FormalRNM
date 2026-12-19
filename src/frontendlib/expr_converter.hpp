// SPDX-License-Identifier: MIT
// Expression conversion: slang::ast::Expression -> formalrnm::ir::ExprPtr.
#pragma once

#include "ast_converter_base.hpp"
#include "ir.hpp"

#include <string_view>

namespace slang::ast {
enum class BinaryOperator;
class CallExpression;
class ConcatenationExpression;
class ConditionalExpression;
class ElementSelectExpression;
class Expression;
class RangeSelectExpression;
class ReplicationExpression;
class UnaryExpression;
class ValueExpressionBase;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter final : public AstConverterBase {
public:
    explicit ExprConverter(ConvertContext& ctx);

    std::string_view converterName() const override { return "ExprConverter"; }

    ir::ExprPtr convert(const slang::ast::Expression& expr, const ConvertContext::Env& env);
    ir::ExprPtr convertBinaryOp(slang::ast::BinaryOperator op, const ir::ExprPtr& rawL,
                                const ir::ExprPtr& rawR, const ir::Sort& resultSort);

private:
    ir::ExprPtr convertNamedValue(const slang::ast::ValueExpressionBase& nv,
                                  const slang::ast::Expression& expr,
                                  const ConvertContext::Env& env);
    ir::ExprPtr convertUnaryOp(const slang::ast::UnaryExpression& u,
                               const ConvertContext::Env& env);
    ir::ExprPtr convertConditionalOp(const slang::ast::ConditionalExpression& c,
                                     const ConvertContext::Env& env);
    ir::ExprPtr convertConcatenation(const slang::ast::ConcatenationExpression& cat,
                                     const ConvertContext::Env& env);
    ir::ExprPtr convertReplication(const slang::ast::ReplicationExpression& rep,
                                   const ConvertContext::Env& env);
    ir::ExprPtr convertElementSelect(const slang::ast::ElementSelectExpression& sel,
                                     const ConvertContext::Env& env);
    ir::ExprPtr convertRangeSelect(const slang::ast::RangeSelectExpression& sel,
                                   const ConvertContext::Env& env);
    ir::ExprPtr convertSystemCall(const slang::ast::CallExpression& call,
                                  const ConvertContext::Env& env);
};

} // namespace formalrnm::frontend
