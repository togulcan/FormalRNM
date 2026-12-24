// SPDX-License-Identifier: MIT
//
// Assertion conversion: immediate and concurrent SVA subset -> ir::Property.
#pragma once

#include "ast_converter_base.hpp"
#include "monitor_builder.hpp"
#include "sequence_converter.hpp"

#include <string>
#include <vector>

namespace slang::ast {
class AssertionExpr;
class BinaryAssertionExpr;
class ConcurrentAssertionStatement;
class ImmediateAssertionStatement;
} // namespace slang::ast

namespace formalrnm::frontend {

class ExprConverter;

class AssertionConverter final : public AstConverterBase {
public:
    AssertionConverter(ConvertContext& ctx, ExprConverter& expr);

    void convertImmediate(const slang::ast::ImmediateAssertionStatement& ia, const Env& env,
                          const ir::ExprPtr& pathCond, const std::string& label);

    /// `pathCond` is the condition under which procedural code reaches the assertion; no attempt
    /// starts in a cycle where it is false. `isInClockedBlock` tells that this code has a clock.
    void convertConcurrent(const slang::ast::ConcurrentAssertionStatement& ca,
                           const ir::ExprPtr& pathCond, const std::string& label,
                           bool isInClockedBlock);

private:
    using PastReqs = ConvertContext::PastReqs;

    /// What all parts of one concurrent assertion share.
    struct Spec {
        ir::Property prop;       ///< Name, kind, and location are set.
        ir::ExprPtr pathCond;    ///< See `convertConcurrent`.
        ir::ExprPtr disableCond; ///< `disable iff`; false if there is none.
        ir::ExprPtr notDisabled;
    };

    /// Removes the clocking event and `disable iff` from a property, also inside named ones, and
    /// returns what remains. `disableCond` receives the condition. Unless the property names a clock
    /// or `hasClock` is set, `default clocking` applies.
    const slang::ast::AssertionExpr& convertHeader(const slang::ast::AssertionExpr& spec,
                                                   bool hasClock, ir::ExprPtr& disableCond);
    void convertSpec(const slang::ast::AssertionExpr& spec, Spec& s);
    void convertImplication(const slang::ast::BinaryAssertionExpr& bin, Spec& s);
    void convertConsequent(const std::vector<SequenceStep>& steps, const ir::ExprPtr& trigger,
                           Spec& s, bool recordAntecedent);
    /// Holds unless a match of the last step, `##[dMin:dMax] cond`, is overdue.
    ir::ExprPtr checkWindow(const SequenceStep& step, const ir::ExprPtr& trigger,
                            const ir::ExprPtr& cond, const Spec& s);
    void addProperty(Spec& s, ir::ExprPtr enable, ir::ExprPtr cond);

    ExprConverter& expr_;
    MonitorBuilder monitors_;
    SequenceConverter sequences_;
};

} // namespace formalrnm::frontend
