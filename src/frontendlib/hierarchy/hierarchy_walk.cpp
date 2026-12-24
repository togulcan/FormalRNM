// SPDX-License-Identifier: MIT
#include "hierarchy_walk.hpp"

#include <slang/ast/symbols/BlockSymbols.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/MemberSymbols.h>
#include <slang/numeric/SVInt.h>

#include <cstdint>

namespace formalrnm::frontend {

namespace ast = slang::ast;

void forEachChildScope(const ast::Symbol& member, const std::string& prefix, const ScopeFn& fn) {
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

void forEachInstance(const ast::Symbol& member, const std::string& name, const InstanceFn& fn) {
    if (const auto* arr = member.as_if<ast::InstanceArraySymbol>()) {
        for (size_t i = 0; i < arr->elements.size(); ++i) {
            const int64_t idx = int64_t{arr->range.lower()} + static_cast<int64_t>(i);
            forEachInstance(*arr->elements[i], name + "[" + std::to_string(idx) + "]", fn);
        }
        return;
    }
    fn(member, name);
}

bool isInertMember(const ast::Symbol& member) {
    switch (member.kind) {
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

} // namespace formalrnm::frontend
