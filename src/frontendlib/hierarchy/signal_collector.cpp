// SPDX-License-Identifier: MIT
#include "signal_collector.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "hierarchy_walk.hpp"
#include "loop_counters.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/PortSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/Type.h>

#include <utility>

namespace formalrnm::frontend {

namespace ast = slang::ast;

void SignalCollector::collect(const ast::InstanceSymbol& top) {
    for (const auto* port : top.body.getPortList()) {
        if (const auto* p = port->as_if<ast::PortSymbol>(); p && p->internalSymbol)
            topPorts_.insert(p->internalSymbol);
    }
    ctx_.setLoopCounters(findLoopCounters(top));
    collectScope(top.body, "");
}

void SignalCollector::collectScope(const ast::Scope& scope, const std::string& prefix) {
    for (const auto& member : scope.members()) {
        try {
            collectMember(member, prefix);
        } catch (const ConvertError& err) {
            ctx_.diag().rethrowWithLocation(err, member.location);
        }
    }
}

void SignalCollector::collectVariable(const ast::ValueSymbol& var, const std::string& prefix) {
    if (ctx_.isLoopCounter(var))
        return;
    for (const auto& leaf : TypeConverter::flattenLeaves(var.getType())) {
        ctx_.symbols().add(EnvKey{&var, leaf.suffix},
                           {
                               .name = prefix + std::string(var.name) + leaf.suffix.str(),
                               .sort = leaf.sort,
                               .kind = ir::SignalKind::Input,
                               .location = ctx_.locString(var.location),
                               .isTopPort = topPorts_.contains(&var),
                           });
    }
}

void SignalCollector::collectMember(const ast::Symbol& member, const std::string& prefix) {
    switch (member.kind) {
        case ast::SymbolKind::Variable:
        case ast::SymbolKind::Net: collectVariable(member.as<ast::ValueSymbol>(), prefix); return;

        case ast::SymbolKind::Instance:
        case ast::SymbolKind::InstanceArray:
            forEachInstance(member, prefix + std::string(member.name),
                            [&](const ast::Symbol& elem, const std::string& name) {
                                if (const auto* child = elem.as_if<ast::InstanceSymbol>()) {
                                    collectInOutAliases(*child);
                                    collectScope(child->body, name + ".");
                                } else if (elem.kind != ast::SymbolKind::PrimitiveInstance) {
                                    throw ConvertError("unsupported kind of instance array");
                                }
                            });
            return;

        case ast::SymbolKind::GenerateBlock:
        case ast::SymbolKind::GenerateBlockArray:
            forEachChildScope(member, prefix,
                              [&](const ast::Scope& scope, const std::string& childPrefix) {
                                  collectScope(scope, childPrefix);
                              });
            return;

        case ast::SymbolKind::ProceduralBlock:
        case ast::SymbolKind::ContinuousAssign:
        case ast::SymbolKind::PrimitiveInstance: return; // converted once all signals are known

        case ast::SymbolKind::SpecifyBlock:
            ctx_.diag().warn("specify block" + ctx_.diag().at(member.location) +
                             " is ignored (zero-delay cycle model)");
            return;

        default:
            // Dropping an item that does something would silently change the design.
            if (!isInertMember(member)) {
                throw ConvertError("unsupported module item (" +
                                   std::string(ast::toString(member.kind)) + ")" +
                                   (member.name.empty() ? std::string{}
                                                        : " '" + std::string(member.name) + "'"));
            }
            return;
    }
}

void SignalCollector::collectInOutAliases(const ast::InstanceSymbol& child) {
    Env emptyEnv;
    for (const auto* conn : child.getPortConnections()) {
        if (!conn || conn->port.kind != ast::SymbolKind::Port)
            continue;
        const auto& port = conn->port.as<ast::PortSymbol>();
        if (port.direction != ast::ArgumentDirection::InOut)
            continue;
        if (!port.internalSymbol || !ast::ValueSymbol::isKind(port.internalSymbol->kind))
            continue;
        const ast::Expression* connExpr = conn->getExpression();
        if (!connExpr || connExpr->kind == ast::ExpressionKind::EmptyArgument)
            continue;

        const ast::Expression* target = connExpr;
        if (const auto* assign = connExpr->as_if<ast::AssignmentExpression>())
            target = &assign->left();

        auto rp = expr_.paths().tryResolve(*target, emptyEnv);
        if (!rp || rp->hasSlice)
            throw ConvertError("unsupported inout port connection target: " +
                               std::string(port.name));

        ctx_.nets().addInOutAlias(port.internalSymbol, {rp->root, rp->unpackedPath});
    }
}

} // namespace formalrnm::frontend
