// SPDX-License-Identifier: MIT
#include "real_int_bridge.hpp"

#include <string>
#include <utility>

namespace formalrnm::prover {

namespace {

/// 2^width in decimal.
std::string pow2DecimalString(uint32_t width) {
    // Base-10^9 big-integer doubling: ~9x fewer steps than per-digit decimal doubling.
    constexpr uint32_t kBase = 1'000'000'000u;
    std::vector<uint32_t> limbs{1u};
    uint32_t rem = width;
    while (rem > 0) {
        uint32_t shift = rem >= 30 ? 30u : rem;
        uint64_t carry = 0;
        for (uint32_t& limb : limbs) {
            uint64_t val = (static_cast<uint64_t>(limb) << shift) + carry;
            limb = static_cast<uint32_t>(val % kBase);
            carry = val / kBase;
        }
        while (carry > 0) {
            limbs.push_back(static_cast<uint32_t>(carry % kBase));
            carry /= kBase;
        }
        rem -= shift;
    }
    std::string out = std::to_string(limbs.back());
    for (size_t i = limbs.size() - 1; i-- > 0;) {
        std::string chunk = std::to_string(limbs[i]);
        out.append(9 - chunk.size(), '0');
        out.append(chunk);
    }
    return out;
}

z3::expr pow2(z3::context& ctx, uint32_t width) {
    if (width < 63)
        return ctx.int_val(static_cast<int64_t>(uint64_t{1} << width));
    return ctx.int_val(pow2DecimalString(width).c_str());
}

} // namespace

z3::expr RealIntBridge::intToReal(const z3::expr& bv, bool isSigned) {
    z3::context& ctx = bv.ctx();
    const z3::expr u = z3::bv2int(bv, /*is_signed=*/false);
    if (!isSigned)
        return z3::to_real(u);
    // Express signed bv2int in terms of unsigned bv2int so Z3's E-graph shares
    // the same ubv_to_int term with lowBits() on round-trip conversions.
    const uint32_t width = bv.get_sort().bv_size();
    const z3::expr modulus = pow2(ctx, width);
    const z3::expr half = pow2(ctx, width - 1);
    return z3::to_real(z3::ite(u >= half, u - modulus, u));
}

z3::expr RealIntBridge::realToInt(ir::Op op, const z3::expr& r, uint32_t width) {
    const Key key{op, r.id()};
    auto it = conversions_.find(key);
    if (it == conversions_.end())
        it = conversions_.emplace(key, Conversion{r, roundedInt(op, r), 0, std::nullopt}).first;

    // If a wider encoding already exists, slice its low bits directly without
    // creating another `bv2int` constraint: `(k mod 2^W) mod 2^w == k mod 2^w`.
    Conversion& conv = it->second;
    if (!conv.widestBv || conv.widestWidth < width) {
        conv.widestBv = lowBits(conv.integer, width);
        conv.widestWidth = width;
    }
    return resizeBV(*conv.widestBv, width, /*isSigned=*/false);
}

void RealIntBridge::flush(z3::solver& solver) {
    for (const auto& c : pending_)
        solver.add(c);
    pending_.clear();
}

z3::expr RealIntBridge::roundedInt(ir::Op op, const z3::expr& r) {
    z3::expr k = ctx_.int_const(("__r2i_k_" + aux_.next()).c_str());
    const z3::expr kr = z3::to_real(k);
    const z3::expr zero = ctx_.real_val(0);
    if (op == ir::Op::RealToIntTrunc) {
        const z3::expr one = ctx_.real_val(1);
        pending_.push_back(z3::implies(r >= zero, kr <= r && r < kr + one));
        pending_.push_back(z3::implies(r < zero, kr - one < r && r <= kr));
    } else {
        const z3::expr half = ctx_.real_val("1/2");
        pending_.push_back(z3::implies(r >= zero, kr - half <= r && r < kr + half));
        pending_.push_back(z3::implies(r < zero, kr - half < r && r <= kr + half));
    }
    return k;
}

z3::expr RealIntBridge::lowBits(const z3::expr& k, uint32_t width) {
    if (style_ == LowBits::Direct)
        return z3::int2bv(width, k);
    const std::string idx = aux_.next();
    z3::expr res = ctx_.bv_const(("__r2i_bv_" + idx).c_str(), width);
    const z3::expr q = ctx_.int_const(("__r2i_q_" + idx).c_str());
    const z3::expr modulus = pow2(ctx_, width);
    const z3::expr u = z3::bv2int(res, /*is_signed=*/false);
    // Within the range of the result, q is 0. Leaving it out there spares the solver a search over
    // q, which it otherwise often does not finish on designs with a digitised feedback loop.
    pending_.push_back(z3::ite(k >= 0 && k < modulus, k == u, k == q * modulus + u));
    return res;
}

} // namespace formalrnm::prover
