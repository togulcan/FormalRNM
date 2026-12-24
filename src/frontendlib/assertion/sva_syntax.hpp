// SPDX-License-Identifier: MIT
//
// Questions about the syntax of SVA sequences and properties.
#pragma once

#include <cstdint>
#include <utility>

namespace slang::ast {
class AssertionExpr;
struct SequenceRange;
struct SequenceRepetition;
} // namespace slang::ast

namespace formalrnm::frontend {

/// Longest delay or repetition; each cycle takes a register.
constexpr uint32_t kMaxSequenceDelay = 64;

/// The body of a named sequence or property, if `ae` is nothing but an instance of one. slang has
/// already substituted the arguments.
const slang::ast::AssertionExpr* instanceBody(const slang::ast::AssertionExpr& ae);

/// The repetition applied to `ae`, if any, and the sequence it repeats (null if `ae` itself is a
/// boolean expression).
std::pair<const slang::ast::SequenceRepetition*, const slang::ast::AssertionExpr*> repetitionOf(
    const slang::ast::AssertionExpr& ae);

/// The bounds {min, max} of `##[min:max]` and `[*min:max]`. Throws if they are not supported.
std::pair<uint32_t, uint32_t> boundedDelay(const slang::ast::SequenceRange& range);
std::pair<uint32_t, uint32_t> boundedRepetition(const slang::ast::SequenceRepetition& rep);

} // namespace formalrnm::frontend
