// SPDX-License-Identifier: MIT
// Assertion conversion: immediate and concurrent SVA subset -> ir::Property.
#pragma once

#include "ast_converter_base.hpp"
#include "ir.hpp"

#include <string>
#include <string_view>

namespace slang::ast {
class AssertionExpr;
class ConcurrentAssertionStatement;
class ImmediateAssertionStatement;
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
    ir::ExprPtr convertAssertionBool(const slang::ast::AssertionExpr& ae, bool& usedPast);
    ir::ExprPtr getOrCreateHasPast(const ir::ExprPtr& disableCond);

    ExprConverter& exprConverter_;
};

} // namespace formalrnm::frontend
