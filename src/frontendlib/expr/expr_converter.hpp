// SPDX-License-Identifier: MIT
//
// Expression conversion: slang::ast::Expression -> formalrnm::ir::ExprPtr.
#pragma once

#include "aggregate_converter.hpp"
#include "ast_converter_base.hpp"
#include "dynamic_index.hpp"
#include "env.hpp"
#include "function_inliner.hpp"
#include "item_matcher.hpp"
#include "path_resolver.hpp"
#include "scoped_value.hpp"
#include "select_converter.hpp"
#include "system_functions.hpp"

#include <cstdint>
#include <optional>

namespace slang {
class SVInt;
} // namespace slang
namespace slang::ast {
class AssignmentPatternExpressionBase;
class BinaryExpression;
class CallExpression;
class ConcatenationExpression;
class ConditionalExpression;
class ConversionExpression;
class Expression;
class InsideExpression;
class ReplicationExpression;
class ValueExpressionBase;
} // namespace slang::ast

namespace formalrnm::frontend {

/// Converts scalar expressions, and delegates larger topics to the classes that it consists of.
class ExprConverter final : public AstConverterBase {
public:
    explicit ExprConverter(ConvertContext& ctx);

    /// Required before calls of user-defined functions can be converted.
    void setFunctionInliner(FunctionInliner& inliner) { inliner_ = &inliner; }

    PathResolver& paths() { return paths_; }

    ir::ExprPtr convert(const slang::ast::Expression& expr, const Env& env);
    LeafValueList convertAggregate(const slang::ast::Expression& expr, const Env& env) {
        return aggregates_.convert(expr, env);
    }
    LeafValueList convertFunctionCall(const slang::ast::CallExpression& call, const Env& env);
    /// The condition of `cond ? a : b`, as one bit.
    ir::ExprPtr convertCondition(const slang::ast::ConditionalExpression& expr, const Env& env);
    ir::ExprPtr matchItem(const ir::ExprPtr& value, const slang::ast::Expression& item,
                          WildcardMode mode, const Env& env) {
        return matcher_.match(value, item, mode, env);
    }

    /// The value of an expression that is constant given `env`, such as the index of a loop.
    std::optional<int64_t> evalConstInt(const slang::ast::Expression& expr, const Env& env);

    /// While the result lives, literals with X or Z bits are an error. Operators that observe such
    /// bits (`===`, `!==`, `case`) need this: replacing X by an arbitrary 0/1 value would change
    /// their result.
    ScopedValue<bool> rejectUnknowns() { return {rejectUnknowns_, true}; }

private:
    ir::ExprPtr convertNode(const slang::ast::Expression& expr, const Env& env);
    /// Converts a literal/constant, modelling X/Z bits as a fresh arbitrary value.
    ir::ExprPtr convertInteger(const slang::SVInt& sv, const slang::ast::Expression& expr);
    ir::ExprPtr convertNamedValue(const slang::ast::ValueExpressionBase& expr, const Env& env);
    ir::ExprPtr convertConversion(const slang::ast::ConversionExpression& expr, const Env& env);
    ir::ExprPtr convertBinary(const slang::ast::BinaryExpression& expr, const Env& env);
    ir::ExprPtr convertPower(const slang::ast::BinaryExpression& expr, const ir::ExprPtr& base,
                             const Env& env);
    ir::ExprPtr convertInside(const slang::ast::InsideExpression& expr, const Env& env);
    ir::ExprPtr convertConditional(const slang::ast::ConditionalExpression& expr, const Env& env);
    ir::ExprPtr convertConcatenation(const slang::ast::ConcatenationExpression& expr,
                                     const Env& env);
    ir::ExprPtr convertReplication(const slang::ast::ReplicationExpression& expr, const Env& env);
    ir::ExprPtr convertPackedPattern(const slang::ast::AssignmentPatternExpressionBase& pattern,
                                     const Env& env);
    ir::ExprPtr convertCall(const slang::ast::CallExpression& call, const Env& env);

    DynamicIndex dynamicIndex_;
    PathResolver paths_;
    AggregateConverter aggregates_;
    SelectConverter selects_;
    ItemMatcher matcher_;
    SystemFunctions systemFunctions_;
    FunctionInliner* inliner_ = nullptr;
    bool rejectUnknowns_ = false;
};

} // namespace formalrnm::frontend
