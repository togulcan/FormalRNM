// SPDX-License-Identifier: MIT
// Shared abstract base class for all AST -> IR converter passes.
#pragma once

#include "convert_context.hpp"

#include <string_view>

namespace formalrnm::frontend {

class AstConverterBase {
public:
    explicit AstConverterBase(ConvertContext& ctx) : ctx_(ctx) {}
    virtual ~AstConverterBase() = default;

    AstConverterBase(const AstConverterBase&) = delete;
    AstConverterBase& operator=(const AstConverterBase&) = delete;

    virtual std::string_view converterName() const = 0;

protected:
    ConvertContext& ctx() { return ctx_; }
    const ConvertContext& ctx() const { return ctx_; }
    ir::TransitionSystem& ts() { return ctx_.ts(); }
    const ir::TransitionSystem& ts() const { return ctx_.ts(); }

    ConvertContext& ctx_;
};

} // namespace formalrnm::frontend
