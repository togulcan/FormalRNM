// SPDX-License-Identifier: MIT
//
// Orchestrator wiring the specialized AST conversion and IR validation passes.

#include "convert.hpp"

#include "assertion_converter.hpp"
#include "convert_context.hpp"
#include "expr_converter.hpp"
#include "stmt_converter.hpp"
#include "symbol_converter.hpp"

#include <utility>

namespace formalrnm {

AstConverter::AstConverter(Design& design, ConvertOptions options) :
    design_(design), options_(std::move(options)) {}

ir::TransitionSystem AstConverter::convert() {
    frontend::ConvertContext ctx(design_, options_);
    frontend::ExprConverter exprConverter(ctx);
    frontend::AssertionConverter assertionConverter(ctx, exprConverter);
    frontend::StmtConverter stmtConverter(ctx, exprConverter, assertionConverter);
    exprConverter.setStmtConverter(&stmtConverter);
    frontend::SymbolConverter symbolConverter(ctx, exprConverter, stmtConverter);

    const auto& top = ctx.topInstance();

    // Pass 1: Flatten hierarchy and register all variables/nets.
    symbolConverter.collectHierarchy(top);
    ctx.configureReset();

    // Pass 2: Convert port connections, continuous assigns, procedural blocks, and properties.
    symbolConverter.convertHierarchy(top);

    // Pass 3: Resolve multi-driver/user-defined nets and inout aliases.
    symbolConverter.resolveNets();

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

    // Pass 6: Constant-fold, eliminate redundant width extensions, and hash-cons all expressions.
    ir::simplify(ts);
    ctx.pruneLocals(ts);
    frontend::ConvertContext::markClock(ts);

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
