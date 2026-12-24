// SPDX-License-Identifier: MIT
//
// Arithmetic on bit-vector constants of any width. Bits are stored LSB first, as in
// `Expr::bits()`. Binary operations expect operands of equal width.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace formalrnm::ir {

bool bvIsZero(const std::vector<bool>& b);
bool bvIsOne(const std::vector<bool>& b);
bool bvIsAllOnes(const std::vector<bool>& b);

/// The value as an unsigned number, or nullopt if the vector is wider than 64 bits.
std::optional<uint64_t> bvToU64(const std::vector<bool>& b);
std::vector<bool> u64ToBV(uint64_t v, uint32_t w);
/// Interprets the low `w` bits of `v` as a two's-complement number.
int64_t signExtend64(uint64_t v, uint32_t w);

/// Truncates, or extends with zeros (or copies of the sign bit if `signExt`).
std::vector<bool> bvResize(const std::vector<bool>& b, uint32_t w, bool signExt);

std::vector<bool> bvNot(const std::vector<bool>& a);
std::vector<bool> bvNeg(const std::vector<bool>& a);
std::vector<bool> bvAdd(const std::vector<bool>& a, const std::vector<bool>& b);
std::vector<bool> bvSub(const std::vector<bool>& a, const std::vector<bool>& b);
std::vector<bool> bvMul(const std::vector<bool>& a, const std::vector<bool>& b);

/// Three-way comparisons: negative, zero, or positive.
int bvCmpUnsigned(const std::vector<bool>& a, const std::vector<bool>& b);
int bvCmpSigned(const std::vector<bool>& a, const std::vector<bool>& b);

/// True if all bits from `fromBit` upwards are zero.
bool upperBitsZero(const std::vector<bool>& bits, uint32_t fromBit);
/// True if the value survives truncation to `lowWidth` bits followed by sign extension.
bool upperBitsSignExtended(const std::vector<bool>& bits, uint32_t lowWidth);

} // namespace formalrnm::ir
