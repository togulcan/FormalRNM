// SPDX-License-Identifier: MIT
//
// System functions (`$past`, `$countones`, `$itor`, ...).
#pragma once

#include "env.hpp"
#include "expr_component.hpp"

#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace slang::ast {
class CallExpression;
class Expression;
} // namespace slang::ast

namespace formalrnm::frontend {

/// To support another function, add a handler and list it in `handlers()`.
class SystemFunctions : public ExprComponent {
public:
    using ExprComponent::ExprComponent;

    ir::ExprPtr convert(const slang::ast::CallExpression& call, const Env& env);

private:
    using Args = std::span<const slang::ast::Expression* const>;
    using Handler = ir::ExprPtr (SystemFunctions::*)(const std::string& name, Args args,
                                                     const Env& env);

    static const std::unordered_map<std::string_view, Handler>& handlers();

    ir::ExprPtr countOnes(const std::string& name, Args args, const Env& env);
    ir::ExprPtr isUnknown(const std::string& name, Args args, const Env& env);
    ir::ExprPtr intToReal(const std::string& name, Args args, const Env& env);
    ir::ExprPtr realToInt(const std::string& name, Args args, const Env& env);
    ir::ExprPtr randomValue(const std::string& name, Args args, const Env& env);
    ir::ExprPtr arraySize(const std::string& name, Args args, const Env& env);
    ir::ExprPtr changeSign(const std::string& name, Args args, const Env& env);
    ir::ExprPtr past(const std::string& name, Args args, const Env& env);
    ir::ExprPtr valueChange(const std::string& name, Args args, const Env& env);

    ir::ExprPtr onlyArg(const std::string& name, Args args, const Env& env);
    /// Checks the clocking event that a sampled value function names explicitly.
    void recordClocking(const std::string& name, const slang::ast::Expression& arg);
};

} // namespace formalrnm::frontend
