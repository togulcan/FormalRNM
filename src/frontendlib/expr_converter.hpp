// SPDX-License-Identifier: MIT
// Expression conversion: slang::ast::Expression -> formalrnm::ir::ExprPtr.
#pragma once

#include "ast_converter_base.hpp"
#include "ir.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slang {
class SVInt;
} // namespace slang
namespace slang::ast {
enum class BinaryOperator;
class AssignmentPatternExpressionBase;
class CallExpression;
class ConcatenationExpression;
class ConditionalExpression;
class ElementSelectExpression;
class Expression;
class MemberAccessExpression;
class RangeSelectExpression;
class ReplicationExpression;
class UnaryExpression;
class ValueExpressionBase;
} // namespace slang::ast

namespace formalrnm::frontend {

class StmtConverter;

/// Wildcard rule applied when matching a value against a `case` item or `inside` list.
enum class WildcardMode : uint8_t {
    None,   ///< Plain equality; X/Z bits in the item are rejected.
    ZOnly,  ///< `casez`: Z/? bits in the item are don't-care.
    XAndZ,  ///< `casex`, `case inside`, `==?`: X and Z bits in the item are don't-care.
};

class ExprConverter final : public AstConverterBase {
public:
    using LeafValueList = ConvertContext::LeafValueList;

    /// Resolved target of a symbol / unpacked-member / unpacked-element / packed-slice chain.
    struct ResolvedPath {
        const slang::ast::Symbol* root = nullptr;
        AggregatePath unpackedPath; ///< Empty for scalars; structured field/index steps.
        bool hasSlice = false;
        uint32_t hi = 0;
        uint32_t lo = 0;
    };

    explicit ExprConverter(ConvertContext& ctx);

    std::string_view converterName() const override { return "ExprConverter"; }

    void setStmtConverter(StmtConverter* stmtConverter) { stmtConverter_ = stmtConverter; }

    ir::ExprPtr convert(const slang::ast::Expression& expr, const ConvertContext::Env& env);
    LeafValueList convertAggregate(const slang::ast::Expression& expr,
                                   const ConvertContext::Env& env);
    ir::ExprPtr convertBinaryOp(slang::ast::BinaryOperator op, const ir::ExprPtr& rawL,
                                const ir::ExprPtr& rawR, const ir::Sort& resultSort);

    /// Builds the 1-bit condition that `value` matches `item` (a scalar expression or, for
    /// `inside`, a `[lo:hi]` range) under the given wildcard rule.
    ir::ExprPtr matchItem(const ir::ExprPtr& value, const slang::ast::Expression& item,
                          WildcardMode mode, const ConvertContext::Env& env);

    /// Specializes all expressions in `env` assuming `cond == assumedVal`, pruning
    /// dead ITE branches (e.g. `1.0 / 0.0` inside `if (drv[k].R > 0.0)`) before
    /// downstream Real arithmetic is constructed.
    void specializeEnvUnderCond(ConvertContext::Env& env, const ir::ExprPtr& cond,
                                bool assumedVal) const;

    std::optional<int64_t> evalConstInt(const slang::ast::Expression& expr,
                                        const ConvertContext::Env& env);
    std::pair<uint32_t, uint32_t> evalRangeBounds(const slang::ast::RangeSelectExpression& sel,
                                                  const ConvertContext::Env& env);
    std::optional<ResolvedPath> tryResolvePath(const slang::ast::Expression& expr,
                                               const ConvertContext::Env& env);
    ResolvedPath resolvePath(const slang::ast::Expression& expr, const ConvertContext::Env& env);

private:
    /// Converts a literal/constant, modelling X/Z bits as a fresh arbitrary value.
    ir::ExprPtr convertInteger(const slang::SVInt& sv, const slang::ast::Expression& expr);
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
    ir::ExprPtr convertMemberAccess(const slang::ast::MemberAccessExpression& mem,
                                    const ConvertContext::Env& env);
    ir::ExprPtr convertPackedAssignmentPattern(const slang::ast::AssignmentPatternExpressionBase& pat,
                                               const ConvertContext::Env& env);
    ir::ExprPtr convertSystemCall(const slang::ast::CallExpression& call,
                                  const ConvertContext::Env& env);
    LeafValueList convertUserFunctionCall(const slang::ast::CallExpression& call,
                                          const ConvertContext::Env& env);

    StmtConverter* stmtConverter_ = nullptr;
    /// True while converting operands of an operator that observes X/Z bits (`===`, `!==`,
    /// `case` items), where replacing X by an arbitrary 0/1 value would change the result.
    bool rejectUnknowns_ = false;
};

} // namespace formalrnm::frontend
