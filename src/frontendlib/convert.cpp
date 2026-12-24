// SPDX-License-Identifier: MIT
//
// Orchestrator wiring the specialized AST conversion and IR validation passes.

#include "convert.hpp"

#include "assertion_converter.hpp"
#include "clock_alias.hpp"
#include "convert_context.hpp"
#include "expr_converter.hpp"
#include "hierarchy_converter.hpp"
#include "ir_simplify.hpp"
#include "net_resolver.hpp"
#include "signal_collector.hpp"
#include "stmt_converter.hpp"

#include <utility>

namespace formalrnm {

AstConverter::AstConverter(Design& design, ConvertOptions options) :
    design_(design), options_(std::move(options)) {}

ir::TransitionSystem AstConverter::convert() {
    return run(/*floatingPoint=*/false);
}

ir::TransitionSystem AstConverter::convertForReplay() {
    return run(/*floatingPoint=*/true);
}

ir::TransitionSystem AstConverter::run(bool floatingPoint) {
    frontend::ConvertContext ctx(design_, options_);
    ctx.ts().floatingPoint = floatingPoint;
    frontend::ExprConverter expr(ctx);
    frontend::AssertionConverter assertions(ctx, expr);
    frontend::StmtConverter stmt(ctx, expr, assertions);
    const auto& top = ctx.topInstance();

    // Pass 1: Flatten hierarchy and register all variables/nets.
    frontend::SignalCollector(ctx, expr).collect(top);
    ctx.configureReset();

    // Pass 2: Convert port connections, continuous assigns, procedural blocks, and properties.
    frontend::HierarchyConverter(ctx, expr, stmt).convert(top);

    // Pass 3: Resolve multi-driver/user-defined nets and inout aliases.
    frontend::NetResolver(ctx, stmt.subroutines()).resolve();

    // Pass 4: Finalize deferred initializers independent of source order, validate
    // single global clock domain/edge, and detect combinational/initializer loops.
    ctx.finalizeAndValidate();

    ir::TransitionSystem ts = ctx.takeTransitionSystem();

    // Pass 5: Validate structural, sort, and combinational-acyclicity invariants BEFORE
    // simplification so algebraic identities (e.g. `x * 0 -> 0`) never mask combinational loops.
    try {
        ir::validateOrThrow(ts);
    } catch (const ir::IrValidationError& err) {
        throw ConvertError(err.what());
    }

    if (floatingPoint)
        return ts; // the simplifier computes with exact numbers

    // Pass 6: Constant-fold, eliminate redundant width extensions, and hash-cons all expressions.
    ir::simplify(ts);
    ctx.locals().prune(ts);
    frontend::markClock(ts);

    // Re-verify invariants after simplification.
    try {
        ir::validateOrThrow(ts);
    } catch (const ir::IrValidationError& err) {
        throw ConvertError(err.what());
    }

    return ts;
}

ir::TransitionSystem convert(Design& design, const ConvertOptions& options) {
    return AstConverter(design, options).convert();
}

} // namespace formalrnm
