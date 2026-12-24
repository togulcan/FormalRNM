// SPDX-License-Identifier: MIT
//
// Iteration over the scopes and instances of an elaborated design.
#pragma once

#include <functional>
#include <string>

namespace slang::ast {
class Scope;
class Symbol;
} // namespace slang::ast

namespace formalrnm::frontend {

/// Calls `fn(child, childPrefix)` for every scope directly below `member` in the hierarchy: the
/// instantiated blocks of a generate construct.
using ScopeFn = std::function<void(const slang::ast::Scope& scope, const std::string& prefix)>;
void forEachChildScope(const slang::ast::Symbol& member, const std::string& prefix,
                       const ScopeFn& fn);

/// Calls `fn(element, name)` for `member` itself, or for every element if it is an array of
/// instances (`filter bank[3:0](...)`, also with several dimensions).
using InstanceFn = std::function<void(const slang::ast::Symbol& elem, const std::string& name)>;
void forEachInstance(const slang::ast::Symbol& member, const std::string& name,
                     const InstanceFn& fn);

/// Declarations without behaviour of their own. Everything that uses them refers to them.
bool isInertMember(const slang::ast::Symbol& member);

} // namespace formalrnm::frontend
