// SPDX-License-Identifier: MIT
//
// Registers that observe the design on behalf of a property.
#pragma once

#include "ast_converter_base.hpp"

#include <cstdint>

namespace formalrnm::frontend {

class MonitorBuilder : public AstConverterBase {
public:
    using PastReqs = ConvertContext::PastReqs;

    explicit MonitorBuilder(ConvertContext& ctx) : AstConverterBase(ctx) {}

    /// Holds once enough clock ticks (or gated ticks, for `$past(x, N, gate)`) have elapsed since
    /// time zero that all sampled values in `reqs` exist.
    ir::ExprPtr hasPast(const PastReqs& reqs);
    /// `cond`, restricted to cycles in which all sampled values in `reqs` exist.
    ir::ExprPtr whenHasPast(const PastReqs& reqs, const ir::ExprPtr& cond);

    /// Holds in every cycle that comes `dMin` to `dMax` cycles after one in which `sig` held.
    /// `disable iff` cancels pending delays.
    ir::ExprPtr delay(const ir::ExprPtr& sig, uint32_t dMin, uint32_t dMax,
                      const ir::ExprPtr& disableCond);
};

} // namespace formalrnm::frontend
