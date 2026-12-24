// SPDX-License-Identifier: MIT
#include "net_resolver.hpp"

#include "convert.hpp"
#include "subroutine_converter.hpp"
#include "type_converter.hpp"

#include <slang/ast/symbols/SubroutineSymbols.h>
#include <slang/ast/symbols/VariableSymbols.h>
#include <slang/ast/types/NetType.h>
#include <slang/ast/types/Type.h>

#include <string>
#include <utility>

namespace formalrnm::frontend {

namespace ast = slang::ast;

void NetResolver::resolve() {
    for (const auto& group : ctx_.nets().groups()) {
        const auto& target = group.canonicalTarget;
        const auto leaves = TypeConverter::flattenLeaves(*group.valueType);
        const LeafValueList resolved = combineDrivers(group);
        if (resolved.size() != leaves.size())
            throw ConvertError("resolved net leaf count mismatch for: " +
                               std::string(target.root->name));
        for (size_t k = 0; k < leaves.size(); ++k) {
            const EnvKey key{target.root, target.path.concat(leaves[k].suffix)};
            const auto id = ctx_.findSignal(key);
            if (!id)
                throw ConvertError("unknown net leaf signal: " + std::string(key.root->name) +
                                   key.path.str());
            ctx_.drivers().bindWire(*id, resolved[k].second);
        }
    }
    connectInOutPorts();
}

LeafValueList NetResolver::combineDrivers(const NetDrivers::Group& group) {
    const auto& net = group.canonicalTarget.root->as<ast::NetSymbol>();
    if (const auto* resolver = net.netType.getResolutionFunction())
        return subroutines_.resolveDrivers(*resolver, group.drivers);
    return group.drivers.size() == 1 ? group.drivers[0] : combineWired(group);
}

LeafValueList NetResolver::combineWired(const NetDrivers::Group& group) const {
    const auto& net = group.canonicalTarget.root->as<ast::NetSymbol>();
    const auto kind = net.netType.netKind;
    const bool isAnd = kind == ast::NetType::WAnd || kind == ast::NetType::TriAnd;
    const bool isOr = kind == ast::NetType::WOr || kind == ast::NetType::TriOr;
    if (!isAnd && !isOr) {
        throw ConvertError("multiple drivers on net without a resolution function: " +
                           std::string(net.name) + group.canonicalTarget.path.str());
    }
    LeafValueList out;
    const auto leaves = TypeConverter::flattenLeaves(*group.valueType);
    for (size_t k = 0; k < leaves.size(); ++k) {
        const auto& sort = leaves[k].sort;
        if (!sort.isBV())
            throw ConvertError("built-in wired AND/OR requires bit-vector net: " +
                               std::string(net.name));
        ir::ExprPtr acc;
        for (const auto& driver : group.drivers) {
            const ir::ExprPtr value = TypeConverter::coerceSort(driver[k].second, sort);
            acc = acc ? ir::mkExpr(isAnd ? ir::Op::BitAnd : ir::Op::BitOr, sort, {acc, value})
                      : value;
        }
        out.emplace_back(leaves[k].suffix, std::move(acc));
    }
    return out;
}

void NetResolver::connectInOutPorts() {
    for (const auto& [port, target] : ctx_.nets().inOutAliases()) {
        const auto& type = port->as<ast::ValueSymbol>().getType();
        for (const auto& leaf : TypeConverter::flattenLeaves(type)) {
            const auto childId = ctx_.findSignal(EnvKey{port, leaf.suffix});
            const auto netId =
                ctx_.findSignal(EnvKey{target.root, target.path.concat(leaf.suffix)});
            if (childId && netId && *childId != *netId)
                ctx_.drivers().bindWire(*childId, ts().ref(*netId));
        }
    }
}

} // namespace formalrnm::frontend
