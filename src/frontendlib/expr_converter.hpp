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
class BinaryExpression;
class CallExpression;
class ConcatenationExpression;
class ConditionalExpression;
class ElementSelectExpression;
class Expression;
class MemberAccessExpression;
class RangeSelectExpression;
class ReplicationExpression;
class Type;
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
    /// Splits `{a, b[3:0], {c, d}} = rhs` into its parts, most significant first; any other
    /// target yields a single part. All paths are resolved before anything is written.
    std::vector<TargetPart> splitTarget(const slang::ast::Expression& lhs, const ir::ExprPtr& rhs,
                                        const ConvertContext::Env& env);

    /// All elements that `lhs` may denote, with mutually exclusive conditions. If none holds,
    /// an index is out of range and the assignment has no effect.
    std::vector<DynamicTarget> dynamicTargets(const slang::ast::Expression& lhs,
                                              const ConvertContext::Env& env);

private:
    struct IndexChoices {
        std::vector<std::pair<ir::ExprPtr, int32_t>> values; ///< `index == i`, and `i` itself.
        bool exhaustive = false; ///< The index cannot take any other value.
    };
    struct SliceChoice {
        ir::ExprPtr cond;
        uint32_t hi = 0; ///< Selected bits, clipped to the variable.
        uint32_t lo = 0;
        uint32_t skip = 0; ///< Selected bits below the variable.
    };
    struct SliceChoices {
        std::vector<SliceChoice> slices;
        bool exhaustive = false;
    };

    static uint32_t packedElementWidth(const slang::ast::Type& type);
    IndexChoices indexChoices(const ir::ExprPtr& index, int64_t first, int64_t last) const;
    SliceChoices sliceChoices(const slang::ast::RangeSelectExpression& sel,
                              const ConvertContext::Env& env);
    ir::ExprPtr outOfRangeRead(const ir::Sort& sort, const slang::ast::Expression& expr);
    LeafValueList convertDynamicElement(const slang::ast::ElementSelectExpression& sel,
                                        const ConvertContext::Env& env);
    ir::ExprPtr convertPower(const slang::ast::BinaryExpression& b, const ir::ExprPtr& base,
                             const ir::Sort& resultSort, const ConvertContext::Env& env);
    ir::ExprPtr convertNode(const slang::ast::Expression& expr, const ConvertContext::Env& env);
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
