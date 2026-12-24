// SPDX-License-Identifier: MIT
// Assertion conversion: immediate and concurrent SVA subset -> ir::Property.
#pragma once

#include "ast_converter_base.hpp"
#include "ir.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slang::ast {
class AssertionExpr;
class BinaryAssertionExpr;
class ConcurrentAssertionStatement;
class ImmediateAssertionStatement;
struct SequenceRepetition;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter;

class AssertionConverter final : public AstConverterBase {
public:
    AssertionConverter(ConvertContext& ctx, ExprConverter& exprConverter);

    std::string_view converterName() const override { return "AssertionConverter"; }

    void convertImmediate(const slang::ast::ImmediateAssertionStatement& ia,
                          const ConvertContext::Env& env, const ir::ExprPtr& pathCond,
                          const std::string& label);

    /// `pathCond` is the condition under which procedural code reaches the assertion; no attempt
    /// starts in a cycle where it is false.
    void convertConcurrent(const slang::ast::ConcurrentAssertionStatement& ca,
                           const ir::ExprPtr& pathCond, const std::string& label);

private:
    /// One step of a flattened sequence: `##[dMin:dMax] expr`, where `expr` is boolean.
    struct SequenceStep {
        uint32_t dMin = 0;
        uint32_t dMax = 0;
        const slang::ast::AssertionExpr* expr = nullptr;
    };

    void convertSpec(const slang::ast::ConcurrentAssertionStatement& ca,
                     const ir::ExprPtr& pathCond, const std::string& label);
    /// True if `ae` spans several cycles once instances and parentheses are looked through.
    bool isSequence(const slang::ast::AssertionExpr& ae);
    /// Flattens nested sequences, instances and fixed repetitions of a consequent into steps.
    void flattenSequence(const slang::ast::AssertionExpr& ae, uint32_t dMin, uint32_t dMax,
                         std::vector<SequenceStep>& out);
    /// Holds in every cycle in which a match of `ae` ends that started where `start` held.
    ir::ExprPtr matchEnd(const slang::ast::AssertionExpr& ae, const ir::ExprPtr& start,
                         const ir::ExprPtr& disableCond);
    void convertImplication(const slang::ast::BinaryAssertionExpr& bin, const ir::ExprPtr& pathCond,
                            const ir::ExprPtr& disableCond, ir::Property& prop);
    void convertSequenceConsequent(const std::vector<SequenceStep>& steps,
                                   const ir::ExprPtr& baseTrig, const ir::ExprPtr& disableCond,
                                   ir::Property& prop, bool recordAntecedent);
    ir::ExprPtr delaySignal(const ir::ExprPtr& sig, uint32_t dMin, uint32_t dMax,
                            const ir::ExprPtr& disableCond);
    ir::ExprPtr convertSequenceMatch(const slang::ast::AssertionExpr& ae,
                                     const ir::ExprPtr& disableCond,
                                     ConvertContext::PastReqs& pastReqs,
                                     const ir::ExprPtr& initialSeed = nullptr);
    ir::ExprPtr convertAssertionBool(const slang::ast::AssertionExpr& ae,
                                     ConvertContext::PastReqs& pastReqs);
    ir::ExprPtr getOrCreateHasPast(const ConvertContext::PastReqs& reqs);
    const slang::ast::AssertionExpr& unwrapSequenceParens(const slang::ast::AssertionExpr& ae);

    ExprConverter& exprConverter_;
};

} // namespace formalrnm::frontend
