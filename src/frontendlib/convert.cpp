// SPDX-License-Identifier: MIT
//
// Orchestrator wiring the specialized AST conversion passes together.

#include "convert.hpp"

#include "assertion_converter.hpp"
#include "convert_context.hpp"
#include "expr_converter.hpp"
#include "stmt_converter.hpp"
#include "symbol_converter.hpp"

namespace formalrnm {

AstConverter::AstConverter(Design& design) : design_(design) {}

ir::TransitionSystem AstConverter::convert() {
    frontend::ConvertContext ctx(design_);
    frontend::ExprConverter exprConverter(ctx);
    frontend::AssertionConverter assertionConverter(ctx, exprConverter);
    frontend::StmtConverter stmtConverter(ctx, exprConverter, assertionConverter);
    exprConverter.setStmtConverter(&stmtConverter);
    frontend::SymbolConverter symbolConverter(ctx, exprConverter, stmtConverter);

    const auto& top = ctx.topInstance();

    // Pass 1: Flatten hierarchy and register all variables/nets.
    symbolConverter.collectHierarchy(top);

    // Pass 2: Convert port connections, continuous assigns, procedural blocks, and properties.
    symbolConverter.convertHierarchy(top);

    // Pass 3: Resolve multi-driver/user-defined nets and connect inout port aliases.
    symbolConverter.resolveNets();

    // Pass 4: Finalize deferred initializers, validate single global clock, and detect loops.
    ctx.finalizeAndValidate();

    return ctx.takeTransitionSystem();
}

ir::TransitionSystem convert(Design& design) {
    return AstConverter(design).convert();
}

} // namespace formalrnm
