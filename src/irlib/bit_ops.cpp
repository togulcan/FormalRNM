// SPDX-License-Identifier: MIT
#include "bit_ops.hpp"

#include <algorithm>

namespace formalrnm::ir {

bool bvIsZero(const std::vector<bool>& b) {
    return std::none_of(b.begin(), b.end(), [](bool v) { return v; });
}

bool bvIsAllOnes(const std::vector<bool>& b) {
    return !b.empty() && std::all_of(b.begin(), b.end(), [](bool v) { return v; });
}

bool bvIsOne(const std::vector<bool>& b) {
    if (b.empty() || !b[0])
        return false;
    for (size_t i = 1; i < b.size(); ++i) {
        if (b[i])
            return false;
    }
    return true;
}

std::optional<uint64_t> bvToU64(const std::vector<bool>& b) {
    if (b.size() > 64)
        return std::nullopt;
    uint64_t v = 0;
    for (size_t i = 0; i < b.size(); ++i) {
        if (b[i])
            v |= (uint64_t{1} << i);
    }
    return v;
}

int64_t signExtend64(uint64_t v, uint32_t w) {
    if (w == 0 || w >= 64)
        return static_cast<int64_t>(v);
    uint64_t signBit = uint64_t{1} << (w - 1);
    if (v & signBit)
        v |= (~uint64_t{0} << w);
    return static_cast<int64_t>(v);
}

std::vector<bool> u64ToBV(uint64_t v, uint32_t w) {
    std::vector<bool> out(w, false);
    for (uint32_t i = 0; i < w && i < 64; ++i)
        out[i] = ((v >> i) & 1u) != 0;
    return out;
}

std::vector<bool> bvResize(const std::vector<bool>& b, uint32_t w, bool signExt) {
    bool fill = signExt && !b.empty() && b.back();
    std::vector<bool> out(w, fill);
    for (uint32_t i = 0; i < w && i < b.size(); ++i)
        out[i] = b[i];
    return out;
}

std::vector<bool> bvNot(const std::vector<bool>& a) {
    std::vector<bool> out(a.size());
    for (size_t i = 0; i < a.size(); ++i)
        out[i] = !a[i];
    return out;
}

std::vector<bool> bvAdd(const std::vector<bool>& a, const std::vector<bool>& b) {
    const size_t w = a.size();
    std::vector<bool> out(w, false);
    bool carry = false;
    for (size_t i = 0; i < w; ++i) {
        int s = (a[i] ? 1 : 0) + (b[i] ? 1 : 0) + (carry ? 1 : 0);
        out[i] = (s & 1) != 0;
        carry = (s >= 2);
    }
    return out;
}

std::vector<bool> bvNeg(const std::vector<bool>& a) {
    std::vector<bool> one(a.size(), false);
    if (!one.empty())
        one[0] = true;
    return bvAdd(bvNot(a), one);
}

std::vector<bool> bvSub(const std::vector<bool>& a, const std::vector<bool>& b) {
    return bvAdd(a, bvNeg(b));
}

std::vector<bool> bvMul(const std::vector<bool>& a, const std::vector<bool>& b) {
    const size_t w = a.size();
    if (w <= 64) {
        auto ua = bvToU64(a);
        auto ub = bvToU64(b);
        return u64ToBV((*ua) * (*ub), static_cast<uint32_t>(w));
    }
    std::vector<bool> acc(w, false);
    for (size_t i = 0; i < w; ++i) {
        if (!b[i])
            continue;
        bool carry = false;
        for (size_t j = 0; i + j < w; ++j) {
            int s = (acc[i + j] ? 1 : 0) + (a[j] ? 1 : 0) + (carry ? 1 : 0);
            acc[i + j] = (s & 1) != 0;
            carry = (s >= 2);
        }
    }
    return acc;
}

int bvCmpUnsigned(const std::vector<bool>& a, const std::vector<bool>& b) {
    for (size_t i = a.size(); i-- > 0;) {
        if (a[i] != b[i])
            return a[i] ? 1 : -1;
    }
    return 0;
}

int bvCmpSigned(const std::vector<bool>& a, const std::vector<bool>& b) {
    if (a.empty())
        return 0;
    bool sa = a.back();
    bool sb = b.back();
    if (sa != sb)
        return sa ? -1 : 1; // negative < non-negative
    return bvCmpUnsigned(a, b);
}

bool upperBitsZero(const std::vector<bool>& bits, uint32_t fromBit) {
    for (size_t i = fromBit; i < bits.size(); ++i) {
        if (bits[i])
            return false;
    }
    return true;
}

bool upperBitsSignExtended(const std::vector<bool>& bits, uint32_t lowWidth) {
    if (lowWidth == 0 || lowWidth > bits.size())
        return false;
    bool sign = bits[lowWidth - 1];
    for (size_t i = lowWidth; i < bits.size(); ++i) {
        if (bits[i] != sign)
            return false;
    }
    return true;
}

} // namespace formalrnm::ir
