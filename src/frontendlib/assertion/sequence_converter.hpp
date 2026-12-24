// SPDX-License-Identifier: MIT
//
// SVA sequences and boolean property expressions.
#pragma once

#include "ast_converter_base.hpp"
#include "monitor_builder.hpp"

#include <cstdint>
#include <vector>

namespace slang::ast {
class AssertionExpr;
class BinaryAssertionExpr;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter;

/// One step of a flattened sequence: `##[dMin:dMax] expr`, where `expr` is boolean.
struct SequenceStep {
    uint32_t dMin = 0;
    uint32_t dMax = 0;
    const slang::ast::AssertionExpr* expr = nullptr;
};

class SequenceConverter : public AstConverterBase {
public:
    using PastReqs = ConvertContext::PastReqs;

    SequenceConverter(ConvertContext& ctx, ExprConverter& expr, MonitorBuilder& monitors) :
        AstConverterBase(ctx), expr_(expr), monitors_(monitors) {}

    /// Looks through instances, parentheses, and clocking events, which it validates.
    const slang::ast::AssertionExpr& unwrap(const slang::ast::AssertionExpr& ae);
    /// True if `ae` spans several cycles once instances and parentheses are looked through.
    bool isSequence(const slang::ast::AssertionExpr& ae);
    /// Flattens nested sequences, instances and fixed repetitions of a consequent into steps.
    std::vector<SequenceStep> flatten(const slang::ast::AssertionExpr& ae);

    /// Holds in every cycle in which a match of `ae` ends that started where `start` held. If `ae`
    /// takes no time, `pastReqs` receives the history that it needs.
    ir::ExprPtr match(const slang::ast::AssertionExpr& ae, const ir::ExprPtr& start,
                      const ir::ExprPtr& disableCond, PastReqs& pastReqs);
    ir::ExprPtr convertBool(const slang::ast::AssertionExpr& ae, PastReqs& pastReqs);
    /// The boolean expression of one step. Its repetition, if any, is up to the caller.
    ir::ExprPtr convertStep(const slang::ast::AssertionExpr& ae, PastReqs& pastReqs);

private:
    void flattenInto(const slang::ast::AssertionExpr& ae, uint32_t dMin, uint32_t dMax,
                     std::vector<SequenceStep>& out);
    ir::ExprPtr matchEnd(const slang::ast::AssertionExpr& ae, const ir::ExprPtr& start,
                         const ir::ExprPtr& disableCond);
    ir::ExprPtr matchRepeated(const slang::ast::AssertionExpr& ae, const ir::ExprPtr& start,
                              const ir::ExprPtr& disableCond);
    ir::ExprPtr convertBinary(const slang::ast::BinaryAssertionExpr& ae, PastReqs& pastReqs);

    ExprConverter& expr_;
    MonitorBuilder& monitors_;
};

} // namespace formalrnm::frontend
