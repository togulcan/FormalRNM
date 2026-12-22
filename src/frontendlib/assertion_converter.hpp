// SPDX-License-Identifier: MIT
// Assertion conversion: immediate and concurrent SVA subset -> ir::Property.
#pragma once

#include "ast_converter_base.hpp"
#include "ir.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace slang::ast {
class AssertionExpr;
class BinaryAssertionExpr;
class ConcurrentAssertionStatement;
class ImmediateAssertionStatement;
class SequenceConcatExpr;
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

    void convertConcurrent(const slang::ast::ConcurrentAssertionStatement& ca,
                           const std::string& label);

private:
    void convertImplication(const slang::ast::BinaryAssertionExpr& bin,
                            const ir::ExprPtr& disableCond, ir::Property& prop);
    void convertSequenceConsequent(const slang::ast::SequenceConcatExpr& concat,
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
    ir::ExprPtr getOrCreateHasPast(const ir::ExprPtr& disableCond,
                                   const ConvertContext::PastReqs& reqs);
    const slang::ast::AssertionExpr& unwrapSequenceParens(const slang::ast::AssertionExpr& ae);

    ExprConverter& exprConverter_;
};

} // namespace formalrnm::frontend
