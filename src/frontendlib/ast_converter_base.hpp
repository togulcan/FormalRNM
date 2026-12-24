// SPDX-License-Identifier: MIT
//
// Base class of everything that converts a part of the AST.
#pragma once

#include "convert_context.hpp"

namespace formalrnm::frontend {

class AstConverterBase {
public:
    AstConverterBase(const AstConverterBase&) = delete;
    AstConverterBase& operator=(const AstConverterBase&) = delete;

protected:
    explicit AstConverterBase(ConvertContext& ctx) : ctx_(ctx) {}
    ~AstConverterBase() = default;

    ir::TransitionSystem& ts() { return ctx_.ts(); }
    const ir::TransitionSystem& ts() const { return ctx_.ts(); }

    ConvertContext& ctx_;
};

} // namespace formalrnm::frontend
