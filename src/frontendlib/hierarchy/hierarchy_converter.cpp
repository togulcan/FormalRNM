// SPDX-License-Identifier: MIT
#include "hierarchy_converter.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "hierarchy_walk.hpp"
#include "stmt_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/MemberSymbols.h>
#include <slang/ast/symbols/PortSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/Type.h>

namespace formalrnm::frontend {

namespace ast = slang::ast;

void HierarchyConverter::convert(const ast::InstanceSymbol& top) { convertScope(top.body, ""); }

void HierarchyConverter::convertScope(const ast::Scope& scope, const std::string& prefix) {
    const ConvertContext::ScopeGuard guard(ctx_, scope, prefix);
    auto forEachMember = [&](auto&& fn) {
        for (const auto& member : scope.members()) {
            try {
                fn(member);
            } catch (const ConvertError& err) {
                ctx_.diag().rethrowWithLocation(err, member.location);
            }
        }
    };
    // Phase A: Continuous assigns and net initializers first so wire aliases (including
    // clock/reset pass-through buffers) are bound before procedural blocks and child instances.
    forEachMember([&](const ast::Symbol& member) { convertDeclaration(member); });
    // Phase B: Child instances, procedural blocks, and generate scopes.
    forEachMember([&](const ast::Symbol& member) { convertBehavior(member, prefix); });
}

void HierarchyConverter::warnIgnoredDelay(const std::string& what, const std::string& loc) {
    ctx_.diag().warn(what + atLocation(loc) + " is ignored (zero-delay cycle model)");
}

void HierarchyConverter::convertDeclaration(const ast::Symbol& member) {
    const std::string loc = ctx_.locString(member.location);
    if (const auto* var = member.as_if<ast::VariableSymbol>()) {
        convertVariableInit(*var);
    } else if (const auto* net = member.as_if<ast::NetSymbol>()) {
        if (net->getDelay())
            warnIgnoredDelay("net declaration delay on '" + std::string(net->name) + "'", loc);
        if (const auto* init = net->getInitializer())
            assigner_.addDriver(*net, {}, net->getType(), expr_.convertAggregate(*init, {}), loc);
    } else if (const auto* assign = member.as_if<ast::ContinuousAssignSymbol>()) {
        if (assign->getDelay())
            warnIgnoredDelay("continuous assignment delay", loc);
        assigner_.convert(assign->getAssignment(), loc);
    }
}

void HierarchyConverter::convertVariableInit(const ast::VariableSymbol& var) {
    const auto* init = var.getInitializer();
    if (!init || var.flags.has(ast::VariableFlags::CompilerGenerated))
        return;
    const auto leaves = TypeConverter::flattenLeaves(var.getType());
    if (leaves.empty())
        return;
    const auto values = expr_.convertAggregate(*init, {});
    if (values.size() != leaves.size())
        throw ConvertError("variable initializer shape mismatch: " + std::string(var.name));
    const std::string loc = ctx_.locString(var.location);
    for (size_t i = 0; i < leaves.size(); ++i) {
        if (auto id = ctx_.findSignal(EnvKey{&var, leaves[i].suffix}))
            ctx_.drivers().bindExplicitInit(*id, values[i].second, /*fromVarDecl=*/true, loc);
    }
}

void HierarchyConverter::convertBehavior(const ast::Symbol& member, const std::string& prefix) {
    switch (member.kind) {
        case ast::SymbolKind::ProceduralBlock:
            processes_.convert(member.as<ast::ProceduralBlockSymbol>());
            break;

        case ast::SymbolKind::PrimitiveInstance:
        case ast::SymbolKind::Instance:
        case ast::SymbolKind::InstanceArray:
            forEachInstance(member, prefix + std::string(member.name),
                            [&](const ast::Symbol& elem, const std::string& name) {
                                if (const auto* gate = elem.as_if<ast::PrimitiveInstanceSymbol>()) {
                                    convertGate(*gate);
                                    return;
                                }
                                const auto& child = elem.as<ast::InstanceSymbol>();
                                convertPorts(child);
                                convertScope(child.body, name + ".");
                            });
            break;

        case ast::SymbolKind::GenerateBlock:
        case ast::SymbolKind::GenerateBlockArray:
            forEachChildScope(member, prefix,
                              [&](const ast::Scope& scope, const std::string& childPrefix) {
                                  convertScope(scope, childPrefix);
                              });
            break;

        default:
            break;
    }
}

void HierarchyConverter::convertGate(const ast::PrimitiveInstanceSymbol& gate) {
    const std::string kind(gate.primitiveType.name);
    const std::string loc = ctx_.locString(gate.location);
    const bool isAnd = kind == "and" || kind == "nand";
    const bool isOr = kind == "or" || kind == "nor";
    const bool isXor = kind == "xor" || kind == "xnor";
    const bool isBuffer = kind == "buf" || kind == "not";
    if (gate.primitiveType.primitiveKind == ast::PrimitiveSymbol::UserDefined ||
        !(isAnd || isOr || isXor || isBuffer))
        throw ConvertError("unsupported primitive '" + kind + "'");
    if (gate.getDelay())
        warnIgnoredDelay("gate delay", loc);

    const auto ports = gate.getPortConnections();
    if (ports.size() < 2)
        throw ConvertError("primitive '" + kind + "' needs an output and an input");
    auto input = [&](size_t i) { return TypeConverter::toBool(expr_.convert(*ports[i], {})); };
    auto drive = [&](size_t i, const ir::ExprPtr& val) {
        const ast::Expression* target = ports[i];
        if (const auto* assign = target->as_if<ast::AssignmentExpression>())
            target = &assign->left();
        const auto sort = TypeConverter::typeToSort(*target->type);
        if (!sort)
            throw ConvertError("unsupported output of primitive '" + kind + "'");
        assigner_.assignScalar(*target, TypeConverter::coerceSort(val, *sort), loc);
    };

    if (isBuffer) { // any number of outputs, then one input
        const ir::ExprPtr in = input(ports.size() - 1);
        for (size_t i = 0; i + 1 < ports.size(); ++i)
            drive(i, kind == "not" ? ir::mkNot(in) : in);
        return;
    }
    ir::ExprPtr acc = input(1);
    for (size_t i = 2; i < ports.size(); ++i) {
        const ir::ExprPtr in = input(i);
        acc = isAnd  ? ir::mkAnd(acc, in)
              : isOr ? ir::mkOr(acc, in)
                     : ir::mkIte(acc, ir::mkNot(in), in);
    }
    const bool inverted = kind == "nand" || kind == "nor" || kind == "xnor";
    drive(0, inverted ? ir::mkNot(acc) : acc);
}

void HierarchyConverter::convertPorts(const ast::InstanceSymbol& child) {
    const std::string loc = ctx_.locString(child.location);
    for (const auto* conn : child.getPortConnections()) {
        // The members of an interface are signals of the interface instance itself.
        if (conn && conn->port.kind != ast::SymbolKind::InterfacePort)
            convertPort(child, *conn, loc);
    }
}

void HierarchyConverter::convertPort(const ast::InstanceSymbol& child,
                                     const ast::PortConnection& conn, const std::string& loc) {
    const std::string name(conn.port.name);
    const auto* port = conn.port.as_if<ast::PortSymbol>();
    if (!port)
        throw ConvertError("port '" + name + "' of '" + std::string(child.name) +
                           "' joins several signals, which is not supported");
    if (port->isNullPort)
        return;
    if (!port->internalSymbol || !ast::ValueSymbol::isKind(port->internalSymbol->kind))
        throw ConvertError("port '" + name + "' of '" + std::string(child.name) +
                           "' is connected to an expression inside the module, which is not "
                           "supported");
    if (port->direction == ast::ArgumentDirection::Ref)
        throw ConvertError("ref port '" + name + "' is not supported");
    const auto leaves =
        TypeConverter::flattenLeaves(port->internalSymbol->as<ast::ValueSymbol>().getType());
    const ast::Expression* outer = conn.getExpression();
    if (leaves.empty() || !outer || outer->kind == ast::ExpressionKind::EmptyArgument)
        return;
    auto innerSignal = [&](size_t i) {
        return ctx_.findSignal(EnvKey{port->internalSymbol, leaves[i].suffix});
    };

    if (port->direction == ast::ArgumentDirection::In) {
        const auto values = expr_.convertAggregate(*outer, {});
        if (values.size() != leaves.size())
            throw ConvertError("input port connection shape mismatch: " + name);
        for (size_t i = 0; i < leaves.size(); ++i) {
            if (const auto id = innerSignal(i))
                ctx_.drivers().bindWire(*id, values[i].second, loc);
        }
    } else if (port->direction == ast::ArgumentDirection::Out) {
        LeafValueList values;
        values.reserve(leaves.size());
        for (size_t i = 0; i < leaves.size(); ++i) {
            const auto id = innerSignal(i);
            if (!id)
                throw ConvertError("unknown signal of output port '" + name + "'");
            values.emplace_back(leaves[i].suffix, ts().ref(*id));
        }
        // slang encodes output port bindings as AssignmentExpression(lhs = EmptyArg).
        const auto* assign = outer->as_if<ast::AssignmentExpression>();
        assigner_.assign(assign ? assign->left() : *outer, values, loc);
    }
}

} // namespace formalrnm::frontend
