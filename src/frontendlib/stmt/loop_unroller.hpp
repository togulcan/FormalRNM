// SPDX-License-Identifier: MIT
//
// Unrolls loops whose number of iterations is known at compile time.
#pragma once

#include "ast_converter_base.hpp"
#include "exec_state.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace slang::ast {
class Expression;
class ForLoopStatement;
class ForeachLoopStatement;
class RepeatLoopStatement;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter;
class StmtConverter;

class LoopUnroller : public AstConverterBase {
public:
    LoopUnroller(ConvertContext& ctx, ExprConverter& expr, StmtConverter& stmt) :
        AstConverterBase(ctx), expr_(expr), stmt_(stmt) {}

    void convertFor(const slang::ast::ForLoopStatement& loop, const ExecState& state);
    void convertForeach(const slang::ast::ForeachLoopStatement& loop, const ExecState& state);
    void convertRepeat(const slang::ast::RepeatLoopStatement& loop, const ExecState& state);

private:
    /// Sets the variables declared by a `for` loop to their initial values.
    void bindLoopVars(const slang::ast::ForLoopStatement& loop, const ExecState& state);
    /// Executes an initialization or step, and keeps the variable it assigns a plain constant.
    void convertStep(const slang::ast::Expression& step, const ExecState& state);
    void convertForeachDim(const slang::ast::ForeachLoopStatement& loop, size_t dim,
                           const ExecState& state);
    void checkIterations(uint64_t count, const std::string& what) const;

    ExprConverter& expr_;
    StmtConverter& stmt_;
};

} // namespace formalrnm::frontend
