// SPDX-License-Identifier: MIT
#include "symbol_converter.hpp"

#include "convert.hpp"
#include "expr_converter.hpp"
#include "stmt_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/Expression.h>
#include <slang/ast/Statement.h>
#include <slang/ast/TimingControl.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/ConversionExpression.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/expressions/OperatorExpressions.h>
#include <slang/ast/expressions/SelectExpressions.h>
#include <slang/ast/statements/ConditionalStatements.h>
#include <slang/ast/statements/MiscStatements.h>
#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/MemberSymbols.h>
#include <slang/ast/symbols/PortSymbols.h>
#include <slang/ast/symbols/SubroutineSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/AllTypes.h>
#include <slang/ast/types/NetType.h>
#include <slang/ast/types/Type.h>

#include <algorithm>
#include <cctype>
#include <optional>
#include <vector>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

/// Calls `fn(child, childPrefix)` for every scope directly below `member` in the hierarchy: the
/// instantiated blocks of a generate construct, or the instances of an (array of) instances.
template<typename Fn>
void forEachChildScope(const ast::Symbol& member, const std::string& prefix, const Fn& fn) {
    switch (member.kind) {
        case ast::SymbolKind::GenerateBlock: {
            const auto& gen = member.as<ast::GenerateBlockSymbol>();
            if (!gen.isUninstantiated)
                fn(static_cast<const ast::Scope&>(gen), prefix + gen.getExternalName() + ".");
            return;
        }
        case ast::SymbolKind::GenerateBlockArray: {
            const auto& arr = member.as<ast::GenerateBlockArraySymbol>();
            for (size_t i = 0; i < arr.entries.size(); ++i) {
                const auto* entry = arr.entries[i];
                if (!entry || entry->isUninstantiated)
                    continue;
                const auto* index = entry->getArrayIndex();
                const std::string idx =
                    index ? index->toString(slang::LiteralBase::Decimal, /*includeBase=*/false)
                          : std::to_string(i);
                fn(static_cast<const ast::Scope&>(*entry),
                   prefix + arr.getExternalName() + "[" + idx + "].");
            }
            return;
        }
        default:
            return;
    }
}

/// Calls `fn(element, name)` for `member` itself, or for every element if it is an array of
/// instances (`filter bank[3:0](...)`, also with several dimensions).
template<typename Fn>
void forEachInstance(const ast::Symbol& member, const std::string& name, const Fn& fn) {
    if (const auto* arr = member.as_if<ast::InstanceArraySymbol>()) {
        for (size_t i = 0; i < arr->elements.size(); ++i) {
            const int64_t idx = int64_t{arr->range.lower()} + static_cast<int64_t>(i);
            forEachInstance(*arr->elements[i], name + "[" + std::to_string(idx) + "]", fn);
        }
        return;
    }
    fn(member, name);
}

/// Declarations without behaviour of their own. Everything that uses them refers to them.
bool isInertMember(ast::SymbolKind kind) {
    switch (kind) {
        case ast::SymbolKind::TransparentMember:
        case ast::SymbolKind::EmptyMember:
        case ast::SymbolKind::ForwardingTypedef:
        case ast::SymbolKind::TypeAlias:
        case ast::SymbolKind::NetType:
        case ast::SymbolKind::Parameter:
        case ast::SymbolKind::TypeParameter:
        case ast::SymbolKind::DefParam:
        case ast::SymbolKind::Specparam:
        case ast::SymbolKind::Port:
        case ast::SymbolKind::MultiPort:
        case ast::SymbolKind::InterfacePort:
        case ast::SymbolKind::Modport:
        case ast::SymbolKind::ExplicitImport:
        case ast::SymbolKind::WildcardImport:
        case ast::SymbolKind::Attribute:
        case ast::SymbolKind::Genvar:
        case ast::SymbolKind::StatementBlock: // reached through its procedural block
        case ast::SymbolKind::Subroutine:
        case ast::SymbolKind::MethodPrototype:
        case ast::SymbolKind::LetDecl:
        case ast::SymbolKind::Sequence:
        case ast::SymbolKind::Property:
        case ast::SymbolKind::Checker:
        case ast::SymbolKind::Primitive:
        case ast::SymbolKind::ClockingBlock:
        case ast::SymbolKind::ClassType:
        case ast::SymbolKind::GenericClassDef:
        case ast::SymbolKind::ElabSystemTask: // evaluated by slang
            return true;
        default: return false;
    }
}

} // namespace

SymbolConverter::SymbolConverter(ConvertContext& ctx, ExprConverter& exprConverter,
                                 StmtConverter& stmtConverter) :
    AstConverterBase(ctx), exprConverter_(exprConverter), stmtConverter_(stmtConverter) {}

void SymbolConverter::collectHierarchy(const ast::InstanceSymbol& top) {
    collectInstance(top, "", /*isTop=*/true);
}

void SymbolConverter::convertHierarchy(const ast::InstanceSymbol& top) {
    convertScope(top.body, "");
}

void SymbolConverter::collectInstance(const ast::InstanceSymbol& inst, const std::string& prefix,
                                      bool isTop) {
    std::unordered_map<const ast::Symbol*, bool> topPortInternals;
    if (isTop) {
        for (const auto* portSym : inst.body.getPortList()) {
            if (portSym->kind == ast::SymbolKind::Port) {
                const auto& port = portSym->as<ast::PortSymbol>();
                if (port.internalSymbol)
                    topPortInternals[port.internalSymbol] = true;
            }
        }
    }
    collectScope(inst.body, prefix, topPortInternals);
}

void SymbolConverter::collectScope(const ast::Scope& scope, const std::string& prefix,
                                   const std::unordered_map<const ast::Symbol*, bool>& topPorts) {
    for (const auto& member : scope.members()) {
        try {
            collectMember(member, prefix, topPorts.contains(&member));
        } catch (const ConvertError& err) {
            ctx_.rethrowWithLocation(err, member.location);
        }
    }
}

void SymbolConverter::collectMember(const ast::Symbol& member, const std::string& prefix,
                                    bool isTopPort) {
    switch (member.kind) {
        case ast::SymbolKind::Variable:
        case ast::SymbolKind::Net: {
            const auto& valSym = member.as<ast::ValueSymbol>();
            const std::string loc = ctx_.locString(member.location);
            for (const auto& leaf : TypeConverter::flattenLeaves(valSym.getType())) {
                std::string fullName = prefix + std::string(valSym.name) + leaf.suffix.str();
                ctx_.registerSignal(ConvertContext::EnvKey{&member, leaf.suffix},
                                    {
                                        .name = std::move(fullName),
                                        .sort = leaf.sort,
                                        .kind = ir::SignalKind::Input,
                                        .location = loc,
                                        .isTopPort = isTopPort,
                                    });
            }
            return;
        }

        case ast::SymbolKind::Instance:
        case ast::SymbolKind::InstanceArray:
            forEachInstance(member, prefix + std::string(member.name),
                            [&](const ast::Symbol& elem, const std::string& name) {
                                if (const auto* child = elem.as_if<ast::InstanceSymbol>()) {
                                    collectChildInOutAliases(*child);
                                    collectInstance(*child, name + ".", /*isTop=*/false);
                                } else if (elem.kind != ast::SymbolKind::PrimitiveInstance) {
                                    throw ConvertError("unsupported kind of instance array");
                                }
                            });
            return;

        case ast::SymbolKind::GenerateBlock:
        case ast::SymbolKind::GenerateBlockArray:
            forEachChildScope(member, prefix,
                              [&](const ast::Scope& scope, const std::string& childPrefix) {
                                  collectScope(scope, childPrefix, {});
                              });
            return;

        case ast::SymbolKind::ProceduralBlock:
        case ast::SymbolKind::ContinuousAssign:
        case ast::SymbolKind::PrimitiveInstance:
            return; // converted once all signals are known

        case ast::SymbolKind::SpecifyBlock:
            ctx_.addWarning("specify block at " + ctx_.locString(member.location) +
                            " is ignored (zero-delay cycle model)");
            return;

        default:
            // Dropping an item that does something would silently change the design.
            if (!isInertMember(member.kind)) {
                throw ConvertError("unsupported module item (" +
                                   std::string(slang::ast::toString(member.kind)) + ")" +
                                   (member.name.empty() ? std::string{}
                                                        : " '" + std::string(member.name) + "'"));
            }
            return;
    }
}

void SymbolConverter::collectChildInOutAliases(const ast::InstanceSymbol& child) {
    ConvertContext::Env emptyEnv;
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

        auto rp = exprConverter_.tryResolvePath(*target, emptyEnv);
        if (!rp || rp->hasSlice)
            throw ConvertError("unsupported inout port connection target: " +
                               std::string(port.name));

        ctx_.recordInOutAlias(port.internalSymbol, {rp->root, rp->unpackedPath});
    }
}

void SymbolConverter::convertScope(const ast::Scope& scope, const std::string& prefix) {
    const ConvertContext::ScopeGuard guard(ctx_, scope, prefix);
    auto forEachMember = [&](auto&& fn) {
        for (const auto& member : scope.members()) {
            try {
                fn(member);
            } catch (const ConvertError& err) {
                ctx_.rethrowWithLocation(err, member.location);
            }
        }
    };
    // Phase A: Continuous assigns and net initializers first so wire aliases (including
    // clock/reset pass-through buffers) are bound before procedural blocks and child instances.
    forEachMember([&](const ast::Symbol& member) { convertDeclaration(member); });
    // Phase B: Child instances, procedural blocks, and generate scopes.
    forEachMember([&](const ast::Symbol& member) { convertBehavior(member, prefix); });
}

void SymbolConverter::convertDeclaration(const ast::Symbol& member) {
    switch (member.kind) {
        case ast::SymbolKind::Variable: {
            const auto& varSym = member.as<ast::VariableSymbol>();
            if (varSym.flags.has(ast::VariableFlags::CompilerGenerated))
                break;
            if (const auto* init = varSym.getInitializer()) {
                auto leaves = TypeConverter::flattenLeaves(varSym.getType());
                if (leaves.empty())
                    break;
                ConvertContext::Env emptyEnv;
                auto vals = exprConverter_.convertAggregate(*init, emptyEnv);
                if (vals.size() != leaves.size()) {
                    throw ConvertError("variable initializer shape mismatch: " +
                                       std::string(varSym.name));
                }
                std::string loc = ctx_.locString(member.location);
                for (size_t i = 0; i < leaves.size(); ++i) {
                    if (auto id = ctx_.findSignal(
                            ConvertContext::EnvKey{&varSym, leaves[i].suffix})) {
                        ctx_.bindExplicitInit(*id, vals[i].second, /*fromVarDecl=*/true, loc);
                    }
                }
            }
            break;
        }

        case ast::SymbolKind::Net: {
            const auto& netSym = member.as<ast::NetSymbol>();
            std::string loc = ctx_.locString(member.location);
            if (netSym.getDelay() != nullptr) {
                ctx_.addWarning("net declaration delay on '" + std::string(netSym.name) + "'" +
                                (loc.empty() ? std::string{} : (" at " + loc)) +
                                " is ignored (zero-delay cycle model)");
            }
            if (const auto* init = netSym.getInitializer()) {
                ConvertContext::Env emptyEnv;
                auto vals = exprConverter_.convertAggregate(*init, emptyEnv);
                recordContinuousDriver(&netSym, {}, netSym.getType(), vals, loc);
            }
            break;
        }

        case ast::SymbolKind::ContinuousAssign: {
            const auto& ca = member.as<ast::ContinuousAssignSymbol>();
            std::string loc = ctx_.locString(member.location);
            if (ca.getDelay() != nullptr) {
                ctx_.addWarning("continuous assignment delay" +
                                (loc.empty() ? std::string{} : (" at " + loc)) +
                                " is ignored (zero-delay cycle model)");
            }
            convertContinuousAssign(ca.getAssignment(), loc);
            break;
        }

        default:
            break;
    }
}

void SymbolConverter::convertBehavior(const ast::Symbol& member, const std::string& prefix) {
    switch (member.kind) {
        case ast::SymbolKind::ProceduralBlock:
            convertProceduralBlock(member.as<ast::ProceduralBlockSymbol>());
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
                                convertChildPortConnections(child);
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

void SymbolConverter::convertGate(const ast::PrimitiveInstanceSymbol& gate) {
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
        ctx_.addWarning("gate delay at " + loc + " is ignored (zero-delay cycle model)");

    const auto ports = gate.getPortConnections();
    if (ports.size() < 2)
        throw ConvertError("primitive '" + kind + "' needs an output and an input");
    ConvertContext::Env emptyEnv;
    auto input = [&](size_t i) { return TypeConverter::toBool(exprConverter_.convert(*ports[i], emptyEnv)); };
    auto drive = [&](size_t i, const ir::ExprPtr& val) {
        const ast::Expression* target = ports[i];
        if (const auto* assign = target->as_if<ast::AssignmentExpression>())
            target = &assign->left();
        const auto sort = TypeConverter::typeToSort(*target->type);
        if (!sort)
            throw ConvertError("unsupported output of primitive '" + kind + "'");
        assignContinuousLhs(*target, TypeConverter::coerceSort(val, *sort), loc);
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

void SymbolConverter::convertChildPortConnections(const ast::InstanceSymbol& child) {
    ConvertContext::Env emptyEnv;
    std::string instLoc = ctx_.locString(child.location);
    for (const auto* conn : child.getPortConnections()) {
        // The members of an interface are signals of the interface instance itself.
        if (!conn || conn->port.kind == ast::SymbolKind::InterfacePort)
            continue;
        const std::string portName(conn->port.name);
        if (conn->port.kind != ast::SymbolKind::Port)
            throw ConvertError("port '" + portName + "' of '" + std::string(child.name) +
                               "' joins several signals, which is not supported");
        const auto& port = conn->port.as<ast::PortSymbol>();
        if (port.isNullPort)
            continue;
        if (!port.internalSymbol || !ast::ValueSymbol::isKind(port.internalSymbol->kind))
            throw ConvertError("port '" + portName + "' of '" + std::string(child.name) +
                               "' is connected to an expression inside the module, which is not "
                               "supported");
        if (port.direction == ast::ArgumentDirection::Ref)
            throw ConvertError("ref port '" + portName + "' is not supported");
        auto leaves =
            TypeConverter::flattenLeaves(port.internalSymbol->as<ast::ValueSymbol>().getType());
        if (leaves.empty())
            continue;
        const ast::Expression* connExpr = conn->getExpression();
        if (!connExpr || connExpr->kind == ast::ExpressionKind::EmptyArgument)
            continue;

        if (port.direction == ast::ArgumentDirection::In) {
            auto vals = exprConverter_.convertAggregate(*connExpr, emptyEnv);
            if (vals.size() != leaves.size())
                throw ConvertError("input port connection shape mismatch: " +
                                   std::string(port.name));
            for (size_t i = 0; i < leaves.size(); ++i) {
                auto childSigId =
                    ctx_.findSignal(ConvertContext::EnvKey{port.internalSymbol, leaves[i].suffix});
                if (childSigId)
                    ctx_.bindWireDriver(*childSigId, vals[i].second, instLoc);
            }
        } else if (port.direction == ast::ArgumentDirection::Out) {
            ExprConverter::LeafValueList childVals;
            childVals.reserve(leaves.size());
            for (const auto& leaf : leaves) {
                auto childSigId =
                    ctx_.findSignal(ConvertContext::EnvKey{port.internalSymbol, leaf.suffix});
                if (!childSigId)
                    throw ConvertError("unknown signal of output port '" + portName + "'");
                childVals.emplace_back(leaf.suffix, ts().ref(*childSigId));
            }
            // slang encodes output port bindings as AssignmentExpression(lhs = EmptyArg).
            if (const auto* assign = connExpr->as_if<ast::AssignmentExpression>()) {
                assignContinuousAggregateLhs(assign->left(), childVals, instLoc);
            } else {
                assignContinuousAggregateLhs(*connExpr, childVals, instLoc);
            }
        }
    }
}

void SymbolConverter::recordContinuousDriver(const ast::Symbol* rootSym,
                                             const AggregatePath& basePath, const ast::Type& lhsType,
                                             const ConvertContext::LeafValueList& values,
                                             const std::string& loc) {
    auto canon = ctx_.resolveInOutAlias(rootSym, basePath);
    if (canon.root->kind == ast::SymbolKind::Net) {
        const auto& canonNet = canon.root->as<ast::NetSymbol>();
        const auto& lhsCanon = lhsType.getCanonicalType();
        const auto& netDataCanon = canonNet.netType.getDataType().getCanonicalType();

        // If assigning a whole unpacked array of nets (e.g. `EEnet rails [0:1]; assign rails = ...`),
        // split per array element so each net element resolves independently.
        if (lhsCanon.kind == ast::SymbolKind::FixedSizeUnpackedArrayType &&
            !lhsCanon.isMatching(netDataCanon)) {
            const auto& arrTy = lhsCanon.as<ast::FixedSizeUnpackedArrayType>();
            auto elemLeaves = TypeConverter::flattenLeaves(arrTy.elementType);
            if (!elemLeaves.empty() &&
                values.size() == arrTy.range.width() * elemLeaves.size()) {
                const int32_t step = arrTy.range.isDescending() ? -1 : 1;
                int32_t idx = arrTy.range.left;
                size_t offset = 0;
                for (uint32_t c = 0; c < arrTy.range.width(); ++c, idx += step) {
                    ConvertContext::LeafValueList elemVals;
                    elemVals.reserve(elemLeaves.size());
                    for (size_t k = 0; k < elemLeaves.size(); ++k)
                        elemVals.emplace_back(elemLeaves[k].suffix, values[offset + k].second);
                    offset += elemLeaves.size();
                    recordContinuousDriver(canon.root, canon.path.withIndex(idx),
                                           arrTy.elementType, elemVals, loc);
                }
                return;
            }
        }

        ctx_.addNetDriver(canon, lhsType, values);
        return;
    }

    auto leaves = TypeConverter::flattenLeaves(lhsType);
    if (leaves.size() != values.size())
        throw ConvertError("continuous aggregate assignment leaf count mismatch");
    for (size_t i = 0; i < leaves.size(); ++i) {
        ConvertContext::EnvKey key{canon.root, canon.path.concat(leaves[i].suffix)};
        auto id = ctx_.findSignal(key);
        if (!id)
            throw ConvertError("unknown LHS signal: " + std::string(canon.root->name) +
                               key.path.str());
        ctx_.bindWireDriver(*id, values[i].second, loc);
    }
}

void SymbolConverter::assignContinuousLhs(const ast::Expression& lhs, const ir::ExprPtr& rhs,
                                          const std::string& loc) {
    ConvertContext::Env emptyEnv;
    for (const auto& [expr, rp, value] : exprConverter_.splitTarget(lhs, rhs, emptyEnv)) {
        if (!rp.hasSlice) {
            recordContinuousDriver(rp.root, rp.unpackedPath, *expr->type,
                                   {{AggregatePath{}, value}}, loc);
            continue;
        }
        auto canon = ctx_.resolveInOutAlias(rp.root, rp.unpackedPath);
        auto id = ctx_.findSignal(canon);
        if (!id)
            throw ConvertError("unknown LHS signal: " + std::string(canon.root->name) +
                               canon.path.str());
        ctx_.bindWireSliceDriver(*id, rp.hi, rp.lo, value, loc);
    }
}

void SymbolConverter::assignContinuousAggregateLhs(const ast::Expression& lhs,
                                                   const ConvertContext::LeafValueList& values,
                                                   const std::string& loc) {
    auto leaves = TypeConverter::flattenLeaves(*lhs.type);
    if (leaves.size() == 1 && leaves[0].suffix.empty()) {
        if (values.size() != 1)
            throw ConvertError("continuous aggregate/scalar assignment shape mismatch");
        assignContinuousLhs(lhs, values[0].second, loc);
        return;
    }

    ConvertContext::Env emptyEnv;
    auto rp = exprConverter_.resolvePath(lhs, emptyEnv);
    if (rp.hasSlice)
        throw ConvertError("unexpected packed slice on aggregate continuous assignment LHS");
    if (leaves.size() != values.size())
        throw ConvertError("continuous aggregate assignment leaf count mismatch");

    recordContinuousDriver(rp.root, rp.unpackedPath, *lhs.type, values, loc);
}

void SymbolConverter::resolveNets() {
    for (const auto& group : ctx_.netDrivers()) {
        const auto& netSym = group.canonicalTarget.root->as<ast::NetSymbol>();
        const ast::SubroutineSymbol* resolver = netSym.netType.getResolutionFunction();
        auto leaves = TypeConverter::flattenLeaves(*group.valueType);

        ConvertContext::LeafValueList resolved;
        if (resolver != nullptr) {
            resolved = stmtConverter_.convertResolutionFunction(*resolver, group.drivers);
        } else if (group.drivers.size() == 1) {
            resolved = group.drivers[0];
        } else {
            const auto nk = netSym.netType.netKind;
            const bool isWAnd = (nk == ast::NetType::WAnd || nk == ast::NetType::TriAnd);
            const bool isWOr = (nk == ast::NetType::WOr || nk == ast::NetType::TriOr);
            if (!isWAnd && !isWOr) {
                throw ConvertError("multiple drivers on net without a resolution function: " +
                                   std::string(netSym.name) + group.canonicalTarget.path.str());
            }
            resolved.reserve(leaves.size());
            for (size_t k = 0; k < leaves.size(); ++k) {
                if (!leaves[k].sort.isBV())
                    throw ConvertError("built-in wired AND/OR requires bit-vector net: " +
                                       std::string(netSym.name));
                ir::ExprPtr acc =
                    TypeConverter::coerceSort(group.drivers[0][k].second, leaves[k].sort);
                for (size_t d = 1; d < group.drivers.size(); ++d) {
                    ir::ExprPtr rhs =
                        TypeConverter::coerceSort(group.drivers[d][k].second, leaves[k].sort);
                    acc = ir::mkExpr(isWAnd ? ir::Op::BitAnd : ir::Op::BitOr, leaves[k].sort,
                                     {acc, rhs});
                }
                resolved.emplace_back(leaves[k].suffix, std::move(acc));
            }
        }

        if (resolved.size() != leaves.size())
            throw ConvertError("resolved net leaf count mismatch for: " +
                               std::string(netSym.name));

        for (size_t k = 0; k < leaves.size(); ++k) {
            ConvertContext::EnvKey key{group.canonicalTarget.root,
                                       group.canonicalTarget.path.concat(leaves[k].suffix)};
            auto id = ctx_.findSignal(key);
            if (!id)
                throw ConvertError("unknown net leaf signal: " + std::string(netSym.name) +
                                   key.path.str());
            ctx_.bindWireDriver(*id, resolved[k].second);
        }
    }

    // Connect each child `inout` port's local signal leaves to read the resolved canonical net.
    for (const auto& [childPortSym, canonTarget] : ctx_.inOutAliases()) {
        auto leaves = TypeConverter::flattenLeaves(childPortSym->as<ast::ValueSymbol>().getType());
        for (const auto& leaf : leaves) {
            auto childId = ctx_.findSignal(ConvertContext::EnvKey{childPortSym, leaf.suffix});
            auto canonId = ctx_.findSignal(
                ConvertContext::EnvKey{canonTarget.root, canonTarget.path.concat(leaf.suffix)});
            if (childId && canonId && *childId != *canonId)
                ctx_.bindWireDriver(*childId, ts().ref(*canonId));
        }
    }
}

void SymbolConverter::convertContinuousAssign(const ast::Expression& expr,
                                              const std::string& loc) {
    const auto* assign = expr.as_if<ast::AssignmentExpression>();
    if (!assign)
        throw ConvertError("expected assignment expression in continuous assign");
    ConvertContext::Env emptyEnv;
    auto lhsLeaves = TypeConverter::flattenLeaves(*assign->left().type);
    if (lhsLeaves.size() > 1 || (!lhsLeaves.empty() && !lhsLeaves[0].suffix.empty())) {
        auto vals = exprConverter_.convertAggregate(assign->right(), emptyEnv);
        assignContinuousAggregateLhs(assign->left(), vals, loc);
        return;
    }
    ir::ExprPtr rhs = exprConverter_.convert(assign->right(), emptyEnv);
    assignContinuousLhs(assign->left(), rhs, loc);
}

bool SymbolConverter::isConfiguredResetEvent(const ast::SignalEventControl& ev) const {
    if (!ctx_.resetSignal())
        return false;
    const auto* nv = ev.expr.as_if<ast::ValueExpressionBase>();
    if (!nv)
        return false;
    auto id = ctx_.findSignal(&nv->symbol);
    if (!id)
        return false;
    return ctx_.resolveWireAlias(*id) == *ctx_.resetSignal();
}

bool SymbolConverter::matchesResetCond(const ast::Expression& condExpr, ir::SignalId targetSigId,
                                       bool activeLow) const {
    const ast::Expression* inner = &condExpr;
    bool negated = false;
    while (inner->kind == ast::ExpressionKind::UnaryOp) {
        const auto& u = inner->as<ast::UnaryExpression>();
        if (u.op == ast::UnaryOperator::LogicalNot || u.op == ast::UnaryOperator::BitwiseNot) {
            negated = !negated;
            inner = &u.operand();
        } else {
            break;
        }
    }
    while (inner->kind == ast::ExpressionKind::Conversion)
        inner = &inner->as<ast::ConversionExpression>().operand();

    // Also match explicit comparisons such as `rst_n == 1'b0`, `1'b0 == rst_n`, `rst == 1'b1`.
    if (inner->kind == ast::ExpressionKind::BinaryOp) {
        const auto& bin = inner->as<ast::BinaryExpression>();
        if (bin.op == ast::BinaryOperator::Equality || bin.op == ast::BinaryOperator::Inequality ||
            bin.op == ast::BinaryOperator::CaseEquality ||
            bin.op == ast::BinaryOperator::CaseInequality) {
            auto trySide = [&](const ast::Expression& sigExpr,
                               const ast::Expression& valExpr) -> std::optional<bool> {
                const ast::Expression* s = &sigExpr;
                while (s->kind == ast::ExpressionKind::Conversion)
                    s = &s->as<ast::ConversionExpression>().operand();
                const auto* nv = s->as_if<ast::ValueExpressionBase>();
                if (!nv)
                    return std::nullopt;
                auto id = ctx_.findSignal(&nv->symbol);
                if (!id || ctx_.resolveWireAlias(*id) != targetSigId)
                    return std::nullopt;
                auto cv = ctx_.evalConstInt(valExpr);
                if (!cv || (*cv != 0 && *cv != 1))
                    return std::nullopt;
                bool isNe = (bin.op == ast::BinaryOperator::Inequality ||
                             bin.op == ast::BinaryOperator::CaseInequality);
                bool testsZero = (*cv == 0) ^ isNe ^ negated;
                return testsZero == activeLow;
            };
            if (auto r = trySide(bin.left(), bin.right()))
                return *r;
            if (auto r = trySide(bin.right(), bin.left()))
                return *r;
        }
        return false;
    }

    const auto* nv = inner->as_if<ast::ValueExpressionBase>();
    if (!nv)
        return false;

    auto id = ctx_.findSignal(&nv->symbol);
    if (!id)
        return false;
    return ctx_.resolveWireAlias(*id) == targetSigId && negated == activeLow;
}

const ast::Statement* SymbolConverter::findResetBranch(const ast::Statement& stmt,
                                                       ir::SignalId targetSigId,
                                                       bool activeLow) const {
    const ast::Statement* cur = &stmt;
    while (cur) {
        if (cur->kind == ast::StatementKind::Block) {
            cur = &cur->as<ast::BlockStatement>().body;
        } else if (cur->kind == ast::StatementKind::List) {
            const auto& list = cur->as<ast::StatementList>().list;
            if (list.size() == 1)
                cur = list[0];
            else
                break;
        } else {
            break;
        }
    }
    if (!cur || cur->kind != ast::StatementKind::Conditional)
        return nullptr;
    const auto& cond = cur->as<ast::ConditionalStatement>();
    if (cond.conditions.size() == 1 &&
        matchesResetCond(*cond.conditions[0].expr, targetSigId, activeLow))
        return &cond.ifTrue;
    return nullptr;
}

void SymbolConverter::convertProceduralBlock(const ast::ProceduralBlockSymbol& proc) {
    const ast::Statement& body = proc.getBody();
    std::string loc = ctx_.locString(proc.location);

    if (proc.isFromAssertion) {
        ConvertContext::Env env;
        stmtConverter_.convert(body, env, env, ir::mkTrue(), /*isSequential=*/false);
        return;
    }

    switch (proc.procedureKind) {
        case ast::ProceduralBlockKind::AlwaysComb:
            convertCombinationalBlock(body, loc);
            return;

        case ast::ProceduralBlockKind::AlwaysLatch:
            throw ConvertError("always_latch (level-sensitive latches) is not supported" +
                               (loc.empty() ? std::string{} : (" at " + loc)));

        case ast::ProceduralBlockKind::AlwaysFF:
            convertSequentialBlock(body, /*initiallyClocked=*/true, loc);
            return;

        case ast::ProceduralBlockKind::Always:
            convertSequentialBlock(body, /*initiallyClocked=*/false, loc);
            return;

        case ast::ProceduralBlockKind::Initial:
            convertInitialBlock(body, loc);
            return;

        default:
            throw ConvertError("unsupported procedural block kind");
    }
}

void SymbolConverter::convertCombinationalBlock(const ast::Statement& body,
                                                const std::string& loc) {
    ConvertContext::Env blockingEnv;
    ConvertContext::Env dummyNba;
    stmtConverter_.clearHeldSignals();
    const StmtConverter::RegionGuard region(stmtConverter_, StmtConverter::Region::Combinational);
    stmtConverter_.convert(body, blockingEnv, dummyNba, ir::mkTrue(), /*isSequential=*/false);
    if (!dummyNba.empty()) {
        throw ConvertError(
            "non-blocking assignment (<=) is not supported inside a combinational block");
    }
    for (const auto& [key, val] : blockingEnv) {
        auto id = ctx_.findSignal(key);
        if (!id)
            continue;
        ctx_.bindWireDriver(*id, val, loc);
        if (stmtConverter_.wasHeld(*id) && ctx_.hasWireSelfLoop(*id)) {
            throw ConvertError("latch inferred for '" + ts().signals[*id].name + "'" +
                               (loc.empty() ? std::string{} : (" at " + loc)) +
                               ": not assigned on all paths of the combinational block (assign a "
                               "default value first, or add the missing else/default branch)");
        }
    }
}

void SymbolConverter::convertSequentialBlock(const ast::Statement& body, bool initiallyClocked,
                                             const std::string& loc) {
    if (body.kind != ast::StatementKind::Timed)
        throw ConvertError("unsupported unclocked `always` block" +
                           (loc.empty() ? std::string{} : (" at " + loc)));

    const auto& timed = body.as<ast::TimedStatement>();
    const ast::Statement* inner = &timed.stmt;

    if (timed.timing.kind == ast::TimingControlKind::ImplicitEvent) {
        if (initiallyClocked) {
            throw ConvertError("always_ff requires an explicit clock edge" +
                               (loc.empty() ? std::string{} : (" at " + loc)));
        }
        // `always @*` is combinational.
        convertCombinationalBlock(*inner, loc);
        return;
    }

    std::vector<const ast::SignalEventControl*> events;
    if (timed.timing.kind == ast::TimingControlKind::SignalEvent) {
        events.push_back(&timed.timing.as<ast::SignalEventControl>());
    } else if (timed.timing.kind == ast::TimingControlKind::EventList) {
        for (const auto* ev : timed.timing.as<ast::EventListControl>().events) {
            if (!ev || ev->kind != ast::TimingControlKind::SignalEvent) {
                throw ConvertError("unsupported timing control in sensitivity list" +
                                   (loc.empty() ? std::string{} : (" at " + loc)));
            }
            events.push_back(&ev->as<ast::SignalEventControl>());
        }
    } else {
        throw ConvertError(
            "unsupported timing control in `always` block (delays and non-clock triggers like "
            "`always #delay` are not supported)" +
            (loc.empty() ? std::string{} : (" at " + loc)));
    }

    if (ctx_.multiClock()) {
        convertEventBlock(*inner, events, loc);
        return;
    }

    if (events.empty() || events.size() > 2) {
        throw ConvertError(
            "sensitivity lists must contain one clock edge or one clock edge plus one async reset "
            "edge" +
            (loc.empty() ? std::string{} : (" at " + loc)));
    }

    struct ParsedEvent {
        ir::SignalId sigId = 0;
        bool isPosEdge = true;
    };
    std::vector<ParsedEvent> parsed;
    parsed.reserve(events.size());
    for (const auto* ev : events) {
        bool isPosEdge = true;
        ir::SignalId sigId = ctx_.validateClockSignalEvent(*ev, isPosEdge);
        parsed.push_back({sigId, isPosEdge});
    }

    const ast::Statement* structuralAsyncBranch = nullptr;
    ParsedEvent clockEv = parsed[0];
    std::optional<ParsedEvent> asyncResetEv;

    if (parsed.size() == 2) {
        ir::SignalId canon0 = ctx_.resolveWireAlias(parsed[0].sigId);
        ir::SignalId canon1 = ctx_.resolveWireAlias(parsed[1].sigId);
        if (canon0 == canon1) {
            throw ConvertError("conflicting edges on the same clock signal are not supported" +
                               (loc.empty() ? std::string{} : (" at " + loc)));
        }

        const ast::Statement* br0 = findResetBranch(*inner, canon0, !parsed[0].isPosEdge);
        const ast::Statement* br1 = findResetBranch(*inner, canon1, !parsed[1].isPosEdge);

        if (br1 && !br0) {
            clockEv = parsed[0];
            asyncResetEv = parsed[1];
            structuralAsyncBranch = br1;
        } else if (br0 && !br1) {
            clockEv = parsed[1];
            asyncResetEv = parsed[0];
            structuralAsyncBranch = br0;
        } else if (ctx_.resetSignal() &&
                   ((canon0 == *ctx_.resetSignal()) != (canon1 == *ctx_.resetSignal()))) {
            clockEv = (canon0 == *ctx_.resetSignal()) ? parsed[1] : parsed[0];
        } else {
            throw ConvertError(
                "multi-event sensitivity list must contain one clock edge and one matching "
                "asynchronous reset branch (e.g. `@(posedge clk or negedge rst_n)` with "
                "`if (!rst_n)`)" +
                (loc.empty() ? std::string{} : (" at " + loc)));
        }
    }

    ctx_.recordClockUse(clockEv.sigId, clockEv.isPosEdge,
                        ctx_.locString(timed.timing.sourceRange.start()));

    // Extract `State::init`:
    //   1. Explicit `ConvertOptions::reset`: match ONLY that signal and polarity (sync or async).
    //   2. Default (`autoAsyncReset == true`, no explicit override): match unambiguous structural
    //      async reset edges (`@(posedge clk or negedge/posedge R)` + matching top-level `if`),
    //      never guessing by signal name or synchronous-only `if` conditions.
    //   3. Disabled (`autoAsyncReset == false` and no explicit `reset`): no reset init extraction.
    const ast::Statement* rstBranch = nullptr;
    if (ctx_.resetSignal()) {
        rstBranch = findResetBranch(*inner, *ctx_.resetSignal(), ctx_.resetActiveLow());
    } else if (ctx_.options().autoAsyncReset && structuralAsyncBranch) {
        rstBranch = structuralAsyncBranch;
    }

    if (rstBranch) {
        convertBranchUpdates(*rstBranch, [&](ir::SignalId id, const ir::ExprPtr& val) {
            ctx_.bindResetInit(id, val, loc);
        });
    }
    if (structuralAsyncBranch) {
        ir::ExprPtr rst = TypeConverter::toBool(ts().ref(asyncResetEv->sigId));
        ir::ExprPtr active = asyncResetEv->isPosEdge ? rst : ir::mkNot(rst);
        convertBranchUpdates(*structuralAsyncBranch, [&](ir::SignalId id, const ir::ExprPtr& val) {
            ctx_.bindAsyncReset(id, active, val);
        });
    }

    convertClockedBody(*inner, loc);
}

void SymbolConverter::forEachModuleUpdate(const ConvertContext::Env& blockEnv,
                                          const ConvertContext::Env& nbaEnv,
                                          const UpdateFn& bindFn) {
    // IEEE 1800: NBA overrides blocking at the end of the clock tick; local block variables
    // have no SignalId and are skipped.
    for (const auto& [key, val] : nbaEnv) {
        if (auto id = ctx_.findSignal(key))
            bindFn(*id, val);
    }
    for (const auto& [key, val] : blockEnv) {
        if (nbaEnv.contains(key))
            continue;
        if (auto id = ctx_.findSignal(key))
            bindFn(*id, val);
    }
}

void SymbolConverter::convertBranchUpdates(const ast::Statement& branch, const UpdateFn& bindFn) {
    // Properties inside the branch are dropped here because the full body conversion registers
    // them with the proper path condition.
    const size_t numProps = ts().properties.size();
    ConvertContext::Env blockingEnv;
    ConvertContext::Env nbaEnv;
    const StmtConverter::RegionGuard region(stmtConverter_, StmtConverter::Region::Clocked);
    stmtConverter_.convert(branch, blockingEnv, nbaEnv, ir::mkTrue(), /*isSequential=*/true);
    ctx_.truncateProperties(numProps);
    forEachModuleUpdate(blockingEnv, nbaEnv, bindFn);
}

void SymbolConverter::convertClockedBody(const ast::Statement& body, const std::string& loc) {
    ConvertContext::Env blockingEnv;
    ConvertContext::Env nbaEnv;
    const StmtConverter::RegionGuard region(stmtConverter_, StmtConverter::Region::Clocked);
    stmtConverter_.convert(body, blockingEnv, nbaEnv, ir::mkTrue(), /*isSequential=*/true);
    forEachModuleUpdate(blockingEnv, nbaEnv, [&](ir::SignalId id, const ir::ExprPtr& val) {
        ctx_.bindStateNext(id, val, loc);
    });
}

void SymbolConverter::convertEventBlock(const ast::Statement& body,
                                        const std::vector<const ast::SignalEventControl*>& events,
                                        const std::string& loc) {
    ConvertContext::RegionScope region(ctx_, /*isProperty=*/false, loc);
    std::vector<ClockEvent> resolved;
    resolved.reserve(events.size());
    for (const auto* ev : events)
        resolved.push_back(ctx_.resolveEvent(*ev));

    // Reset edges are ordinary events. A reset branch additionally supplies initial values, under
    // the same rules as in single-clock mode, and the values held during an asynchronous reset.
    const ast::Statement* asyncBranch = nullptr;
    ClockEvent asyncEv;
    if (resolved.size() >= 2) {
        for (const auto& ev : resolved) {
            if (ev.edge == ClockEvent::Edge::Change)
                continue;
            asyncBranch = findResetBranch(body, ctx_.resolveWireAlias(ev.sigId),
                                          ev.edge == ClockEvent::Edge::Neg);
            if (asyncBranch) {
                asyncEv = ev;
                break;
            }
        }
    }
    const ast::Statement* rstBranch = nullptr;
    if (ctx_.resetSignal())
        rstBranch = findResetBranch(body, *ctx_.resetSignal(), ctx_.resetActiveLow());
    else if (ctx_.options().autoAsyncReset)
        rstBranch = asyncBranch;
    ctx_.setRegionEvents(std::move(resolved));

    if (rstBranch) {
        convertBranchUpdates(*rstBranch, [&](ir::SignalId id, const ir::ExprPtr& val) {
            ctx_.bindResetInit(id, val, loc);
        });
    }
    if (asyncBranch) {
        const ir::ExprPtr rst = TypeConverter::toBool(ts().ref(asyncEv.sigId));
        const ir::ExprPtr active = asyncEv.edge == ClockEvent::Edge::Pos ? rst : ir::mkNot(rst);
        convertBranchUpdates(*asyncBranch, [&](ir::SignalId id, const ir::ExprPtr& val) {
            ctx_.bindAsyncReset(id, active, val);
        });
    }
    convertClockedBody(body, loc);
}

void SymbolConverter::convertInitialBlock(const ast::Statement& body, const std::string& loc) {
    ConvertContext::Env blockingEnv;
    ConvertContext::Env nbaEnv;
    const StmtConverter::RegionGuard region(stmtConverter_, StmtConverter::Region::Initial);
    stmtConverter_.convert(body, blockingEnv, nbaEnv, ir::mkTrue(), /*isSequential=*/false);
    if (!nbaEnv.empty())
        throw ConvertError("non-blocking assignment (<=) is not supported in initial blocks");
    for (const auto& [key, val] : blockingEnv) {
        if (auto id = ctx_.findSignal(key))
            ctx_.bindExplicitInit(*id, val, /*fromVarDecl=*/false, loc);
    }
}

} // namespace formalrnm::frontend
