// SPDX-License-Identifier: MIT
//
// Base class of the parts of the expression converter, which call each other recursively.
#pragma once

#include "ast_converter_base.hpp"

namespace formalrnm::frontend {

class ExprConverter;

class ExprComponent : public AstConverterBase {
public:
    ExprComponent(ConvertContext& ctx, ExprConverter& expr) : AstConverterBase(ctx), expr_(expr) {}

protected:
    ~ExprComponent() = default;

    ExprConverter& expr_;
};

} // namespace formalrnm::frontend
