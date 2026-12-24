// SPDX-License-Identifier: MIT
#include "symbol_table.hpp"

#include "convert.hpp"

#include <slang/ast/symbols/MemberSymbols.h>

#include <utility>

namespace formalrnm::frontend {

namespace ast = slang::ast;

namespace {

/// A modport port stands for the interface member it exposes.
const ast::Symbol* canonicalSymbol(const ast::Symbol* sym) {
    while (sym && sym->kind == ast::SymbolKind::ModportPort) {
        const auto* inner = sym->as<ast::ModportPortSymbol>().internalSymbol;
        if (!inner)
            break;
        sym = inner;
    }
    return sym;
}

} // namespace

ir::SignalId SymbolTable::add(EnvKey key, ir::Signal sig) {
    const auto id = ts_.addSignal(std::move(sig));
    signals_[std::move(key)] = id;
    return id;
}

std::optional<ir::SignalId> SymbolTable::find(const EnvKey& key) const {
    if (auto it = signals_.find(key); it != signals_.end())
        return it->second;
    if (const auto* canon = canonicalSymbol(key.root); canon != key.root)
        return find(EnvKey{canon, key.path});
    return std::nullopt;
}

ir::ExprPtr SymbolTable::read(const ast::Symbol& sym, const Env& env,
                              const AggregatePath& path) const {
    EnvKey key{&sym, path};
    if (auto it = env.find(key); it != env.end())
        return it->second;
    if (const auto id = signals_.find(key); id != signals_.end())
        return ts_.ref(id->second);
    if (const auto* canon = canonicalSymbol(&sym); canon != &sym)
        return read(*canon, env, path);
    throw ConvertError("reference to unknown symbol: " + std::string(sym.name) + path.str());
}

} // namespace formalrnm::frontend
