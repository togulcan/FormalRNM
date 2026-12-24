// SPDX-License-Identifier: MIT
#include "ir_simplify.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <utility>

namespace formalrnm::ir {

namespace {

inline size_t hashCombine(size_t seed, size_t v) noexcept {
    return seed ^ (v + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

// --- Arbitrary-width BV constant arithmetic (LSB-first) -------------------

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

// --- Exact overflow-safe 64-bit rational helpers --------------------------

std::optional<int64_t> checkedMul64(int64_t a, int64_t b) {
    if (a == 0 || b == 0)
        return int64_t{0};
    constexpr int64_t kMin64 = std::numeric_limits<int64_t>::min();
    if (a == kMin64 || b == kMin64)
        return std::nullopt;
    bool neg = (a < 0) != (b < 0);
    uint64_t ua = static_cast<uint64_t>(a < 0 ? -a : a);
    uint64_t ub = static_cast<uint64_t>(b < 0 ? -b : b);
    constexpr uint64_t kMax64 = static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
    if (ua > kMax64 / ub)
        return std::nullopt;
    uint64_t prod = ua * ub;
    return neg ? -static_cast<int64_t>(prod) : static_cast<int64_t>(prod);
}

std::optional<int64_t> checkedAdd64(int64_t a, int64_t b) {
    constexpr int64_t kMax64 = std::numeric_limits<int64_t>::max();
    constexpr int64_t kSymMin = -kMax64;
    if (b > 0 && a > kMax64 - b)
        return std::nullopt;
    if (b < 0 && a < kSymMin - b)
        return std::nullopt;
    return a + b;
}

std::optional<SmallRat> makeSmallRat(int64_t num, int64_t den) {
    constexpr int64_t kMin64 = std::numeric_limits<int64_t>::min();
    if (den == 0 || num == kMin64 || den == kMin64)
        return std::nullopt;
    if (den < 0) {
        num = -num;
        den = -den;
    }
    if (num == 0)
        return SmallRat{0, 1};
    int64_t g = std::gcd(num < 0 ? -num : num, den);
    return SmallRat{num / g, den / g};
}

std::optional<int64_t> parseSignedInt64(std::string_view sv) {
    if (sv.empty())
        return std::nullopt;
    bool neg = false;
    size_t i = 0;
    if (sv[0] == '-') {
        neg = true;
        i = 1;
    } else if (sv[0] == '+') {
        i = 1;
    }
    if (i >= sv.size())
        return std::nullopt;
    uint64_t acc = 0;
    constexpr uint64_t kLimit = static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
    for (; i < sv.size(); ++i) {
        char c = sv[i];
        if (c < '0' || c > '9')
            return std::nullopt;
        uint64_t d = static_cast<uint64_t>(c - '0');
        if (acc > (kLimit - d) / 10)
            return std::nullopt;
        acc = acc * 10 + d;
    }
    return neg ? -static_cast<int64_t>(acc) : static_cast<int64_t>(acc);
}

bool realIsZero(const ExprPtr& e) {
    if (!e || e->op != Op::ConstReal)
        return false;
    auto r = parseSmallReal(e->text());
    return r && r->num == 0;
}

bool realIsOne(const ExprPtr& e) {
    if (!e || e->op != Op::ConstReal)
        return false;
    auto r = parseSmallReal(e->text());
    return r && r->num == 1 && r->den == 1;
}

bool isSimpleCondAtom(const ExprPtr& c) {
    if (!c || c->sort != Sort::boolean())
        return false;
    if (c->op == Op::Var)
        return true;
    if (c->op == Op::Extract && c->args.size() == 1 && c->args[0]->op == Op::Var)
        return true;
    return false;
}

bool isModularNarrowableOp(Op op) {
    switch (op) {
        case Op::Add:
        case Op::Sub:
        case Op::Mul:
        case Op::BitAnd:
        case Op::BitOr:
        case Op::BitXor:
        case Op::BitNot:
        case Op::Neg:
        case Op::Ite:
            return true;
        default:
            return false;
    }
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

} // namespace

// --- Exact overflow-safe 64-bit rational arithmetic -----------------------

std::optional<SmallRat> parseSmallReal(std::string_view text) {
    if (text.empty())
        return std::nullopt;

    if (auto slash = text.find('/'); slash != std::string_view::npos) {
        auto n = parseSignedInt64(text.substr(0, slash));
        auto d = parseSignedInt64(text.substr(slash + 1));
        if (!n || !d)
            return std::nullopt;
        return makeSmallRat(*n, *d);
    }

    size_t pos = 0;
    bool neg = false;
    if (text[0] == '-') {
        neg = true;
        pos = 1;
    } else if (text[0] == '+') {
        pos = 1;
    }
    if (pos >= text.size())
        return std::nullopt;

    size_t expPos = text.find_first_of("eE", pos);
    std::string_view mantissa = (expPos == std::string_view::npos) ? text.substr(pos)
                                                                   : text.substr(pos, expPos - pos);
    int64_t exp10 = 0;
    if (expPos != std::string_view::npos) {
        auto e = parseSignedInt64(text.substr(expPos + 1));
        if (!e || *e < -30 || *e > 30)
            return std::nullopt;
        exp10 = *e;
    }

    std::string digits;
    digits.reserve(mantissa.size());
    bool seenDot = false;
    bool anyDigit = false;
    int64_t fracCount = 0;
    for (char c : mantissa) {
        if (c == '.') {
            if (seenDot)
                return std::nullopt;
            seenDot = true;
            continue;
        }
        if (c < '0' || c > '9')
            return std::nullopt;
        anyDigit = true;
        if (!digits.empty() || c != '0')
            digits.push_back(c);
        if (seenDot)
            ++fracCount;
    }
    if (!anyDigit)
        return std::nullopt;
    if (digits.empty())
        return SmallRat{0, 1};

    exp10 -= fracCount;
    while (!digits.empty() && digits.back() == '0') {
        digits.pop_back();
        ++exp10;
    }

    auto mag = parseSignedInt64(digits);
    if (!mag)
        return std::nullopt;
    int64_t num = neg ? -*mag : *mag;
    int64_t den = 1;
    if (exp10 > 0) {
        if (exp10 > 18)
            return std::nullopt;
        for (int64_t i = 0; i < exp10; ++i) {
            auto next = checkedMul64(num, 10);
            if (!next)
                return std::nullopt;
            num = *next;
        }
    } else if (exp10 < 0) {
        if (-exp10 > 18)
            return std::nullopt;
        for (int64_t i = 0; i < -exp10; ++i) {
            auto next = checkedMul64(den, 10);
            if (!next)
                return std::nullopt;
            den = *next;
        }
    }
    return makeSmallRat(num, den);
}

std::string formatSmallRat(SmallRat r) {
    if (r.num == 0)
        return "0.0";
    if (r.den == 1)
        return std::to_string(r.num) + ".0";
    return std::to_string(r.num) + "/" + std::to_string(r.den);
}

std::optional<SmallRat> negSmallRat(SmallRat a) {
    return makeSmallRat(-a.num, a.den);
}

std::optional<SmallRat> addSmallRat(SmallRat a, SmallRat b) {
    int64_t g = std::gcd(a.den, b.den);
    auto t1 = checkedMul64(a.num, b.den / g);
    auto t2 = checkedMul64(b.num, a.den / g);
    if (!t1 || !t2)
        return std::nullopt;
    auto num = checkedAdd64(*t1, *t2);
    auto den = checkedMul64(a.den / g, b.den);
    if (!num || !den)
        return std::nullopt;
    return makeSmallRat(*num, *den);
}

std::optional<SmallRat> subSmallRat(SmallRat a, SmallRat b) {
    auto nb = negSmallRat(b);
    if (!nb)
        return std::nullopt;
    return addSmallRat(a, *nb);
}

std::optional<SmallRat> mulSmallRat(SmallRat a, SmallRat b) {
    if (a.num == 0 || b.num == 0)
        return SmallRat{0, 1};
    int64_t an = a.num < 0 ? -a.num : a.num;
    int64_t bn = b.num < 0 ? -b.num : b.num;
    int64_t g1 = std::gcd(an, b.den);
    int64_t g2 = std::gcd(bn, a.den);
    auto num = checkedMul64(a.num / g1, b.num / g2);
    auto den = checkedMul64(a.den / g2, b.den / g1);
    if (!num || !den)
        return std::nullopt;
    return makeSmallRat(*num, *den);
}

std::optional<SmallRat> divSmallRat(SmallRat a, SmallRat b) {
    if (b.num == 0)
        return std::nullopt;
    auto inv = makeSmallRat(b.den, b.num);
    if (!inv)
        return std::nullopt;
    return mulSmallRat(a, *inv);
}

std::optional<int> cmpSmallRat(SmallRat a, SmallRat b) {
    if (a.num == b.num && a.den == b.den)
        return 0;
    if (a.num <= 0 && b.num > 0)
        return -1;
    if (a.num >= 0 && b.num < 0)
        return 1;
    if (a.num < 0 && b.num == 0)
        return -1;
    if (a.num > 0 && b.num == 0)
        return 1;
    int64_t g = std::gcd(a.den, b.den);
    auto lhs = checkedMul64(a.num, b.den / g);
    auto rhs = checkedMul64(b.num, a.den / g);
    if (!lhs || !rhs)
        return std::nullopt;
    if (*lhs < *rhs)
        return -1;
    if (*lhs > *rhs)
        return 1;
    return 0;
}

// --- ExprInterner ---------------------------------------------------------

size_t ExprInterner::NodeKeyHash::operator()(const NodeKey& k) const noexcept {
    size_t h = std::hash<uint8_t>{}(static_cast<uint8_t>(k.op));
    h = hashCombine(h, std::hash<uint8_t>{}(static_cast<uint8_t>(k.sort.kind)));
    h = hashCombine(h, std::hash<uint32_t>{}(k.sort.width));
    h = hashCombine(h, std::hash<bool>{}(k.sort.isSigned));
    h = hashCombine(h, std::hash<size_t>{}(k.payload.index()));

    if (const auto* bits = std::get_if<std::vector<bool>>(&k.payload)) {
        h = hashCombine(h, std::hash<std::vector<bool>>{}(*bits));
    } else if (const auto* text = std::get_if<std::string>(&k.payload)) {
        h = hashCombine(h, std::hash<std::string>{}(*text));
    } else if (const auto* var = std::get_if<SignalId>(&k.payload)) {
        h = hashCombine(h, std::hash<SignalId>{}(*var));
    } else if (const auto* sl = std::get_if<SliceRange>(&k.payload)) {
        h = hashCombine(h, std::hash<uint32_t>{}(sl->hi));
        h = hashCombine(h, std::hash<uint32_t>{}(sl->lo));
    }

    for (const Expr* a : k.args)
        h = hashCombine(h, std::hash<const Expr*>{}(a));
    return h;
}

ExprPtr ExprInterner::make(Op op, Sort sort, std::vector<ExprPtr> args, Expr::Payload payload) {
    NodeKey key;
    key.op = op;
    key.sort = sort;
    key.payload = std::move(payload);
    key.args.reserve(args.size());
    for (const auto& a : args)
        key.args.push_back(a.get());

    if (auto it = table_.find(key); it != table_.end())
        return it->second;

    auto node = std::make_shared<Expr>();
    node->op = op;
    node->sort = sort;
    node->args = std::move(args);
    node->payload = key.payload;
    table_.emplace(std::move(key), node);
    return node;
}

ExprPtr ExprInterner::intern(const ExprPtr& e) {
    if (!e)
        return nullptr;
    if (auto it = visited_.find(e.get()); it != visited_.end())
        return it->second;

    std::vector<ExprPtr> newArgs;
    newArgs.reserve(e->args.size());
    for (const auto& a : e->args)
        newArgs.push_back(intern(a));

    ExprPtr canonical = make(e->op, e->sort, std::move(newArgs), e->payload);
    visited_.emplace(e.get(), canonical);
    return canonical;
}

ExprPtr ExprInterner::makeBV(std::vector<bool> bitsLsbFirst, bool isSigned) {
    Sort s = Sort::bv(static_cast<uint32_t>(bitsLsbFirst.size()), isSigned);
    return make(Op::ConstBV, s, {}, std::move(bitsLsbFirst));
}

ExprPtr ExprInterner::makeBV(uint64_t value, uint32_t width, bool isSigned) {
    return makeBV(u64ToBV(value, width), isSigned);
}

ExprPtr ExprInterner::makeReal(std::string text) {
    return make(Op::ConstReal, Sort::real(), {}, std::move(text));
}

ExprPtr ExprInterner::makeVar(SignalId id, Sort sort) {
    return make(Op::Var, sort, {}, id);
}

ExprPtr ExprInterner::makeExtract(ExprPtr a, uint32_t hi, uint32_t lo) {
    return make(Op::Extract, Sort::bv(hi - lo + 1, false), {std::move(a)}, SliceRange{hi, lo});
}

// --- IrSimplifier ---------------------------------------------------------

ExprPtr IrSimplifier::narrowBV(const ExprPtr& e, Sort targetSort) {
    if (!e || !e->sort.isBV() || !targetSort.isBV())
        return e;
    const uint32_t tw = targetSort.width;
    const uint32_t sw = e->sort.width;
    if (e->sort == targetSort)
        return e;
    if (tw == sw) {
        if (e->op == Op::ConstBV)
            return interner_.makeBV(e->bits(), targetSort.isSigned);
        if ((e->op == Op::ZExt || e->op == Op::SExt) && e->args.size() == 1)
            return simplifyResize(e->op, targetSort, e->args[0]);
        if ((e->op == Op::RealToIntTrunc || e->op == Op::RealToIntRound) && e->args.size() == 1)
            return interner_.make(e->op, targetSort, {e->args[0]});
        return interner_.make(Op::ZExt, targetSort, {e});
    }
    if (tw > sw) {
        return simplifyResize(Op::ZExt, targetSort, e);
    }

    // Strict narrowing: tw < sw.
    if (e->op == Op::ConstBV)
        return interner_.makeBV(bvResize(e->bits(), tw, false), targetSort.isSigned);

    // `(k mod 2^W) mod 2^w == k mod 2^w`: narrow `$rtoi<32>(r)[w-1:0]` directly to `$rtoi<w>(r)`.
    if ((e->op == Op::RealToIntTrunc || e->op == Op::RealToIntRound) && e->args.size() == 1)
        return interner_.make(e->op, targetSort, {e->args[0]});

    if ((e->op == Op::ZExt || e->op == Op::SExt) && e->args.size() == 1) {
        const ExprPtr& inner = e->args[0];
        if (tw <= inner->sort.width)
            return narrowBV(inner, targetSort);
        return simplifyResize(e->op, targetSort, inner);
    }

    if (e->op == Op::Extract && e->args.size() == 1) {
        ExprPtr ex = simplifyExtract(e->args[0], e->lo() + tw - 1, e->lo());
        return narrowBV(ex, targetSort);
    }

    if (e->op == Op::Concat && !e->args.empty()) {
        ExprPtr ex = simplifyExtract(e, tw - 1, 0);
        return narrowBV(ex, targetSort);
    }

    if (isModularNarrowableOp(e->op)) {
        if (e->op == Op::Ite && e->args.size() == 3) {
            ExprPtr t = narrowBV(e->args[1], targetSort);
            ExprPtr f = narrowBV(e->args[2], targetSort);
            if (t == f)
                return t;
            return simplifyNode(Op::Ite, targetSort, {e->args[0], std::move(t), std::move(f)});
        }
        std::vector<ExprPtr> narrowed;
        narrowed.reserve(e->args.size());
        for (const auto& a : e->args)
            narrowed.push_back(narrowBV(a, targetSort));
        return simplifyNode(e->op, targetSort, narrowed);
    }

    ExprPtr ex = interner_.makeExtract(e, tw - 1, 0);
    if (ex->sort == targetSort)
        return ex;
    return interner_.make(Op::ZExt, targetSort, {std::move(ex)});
}

ExprPtr IrSimplifier::simplifyResize(Op op, Sort targetSort, const ExprPtr& src) {
    if (!src || !src->sort.isBV() || !targetSort.isBV())
        return interner_.make(op, targetSort, {src});

    const uint32_t tw = targetSort.width;
    const uint32_t sw = src->sort.width;

    if (src->sort == targetSort)
        return src;

    if (src->op == Op::ConstBV) {
        bool signExt = (op == Op::SExt) && (tw > sw);
        return interner_.makeBV(bvResize(src->bits(), tw, signExt), targetSort.isSigned);
    }

    // Narrowing ZExt/SExt simply truncates to low tw bits.
    if (tw < sw)
        return narrowBV(src, targetSort);

    // Same-width signedness cast over an inner extension or real->int bridge: collapse directly.
    if (tw == sw) {
        if ((src->op == Op::ZExt || src->op == Op::SExt) && src->args.size() == 1) {
            const ExprPtr& inner = src->args[0];
            if (inner->sort == targetSort)
                return inner;
            if (inner->sort.width <= tw)
                return interner_.make(src->op, targetSort, {inner});
        }
        if ((src->op == Op::RealToIntTrunc || src->op == Op::RealToIntRound) &&
            src->args.size() == 1) {
            return interner_.make(src->op, targetSort, {src->args[0]});
        }
        return interner_.make(Op::ZExt, targetSort, {src});
    }

    // Widening (tw > sw): collapse redundant double extensions of the same kind.
    if (src->op == op && src->args.size() == 1 && src->args[0]->sort.width <= sw)
        return simplifyResize(op, targetSort, src->args[0]);

    // Zero-extending an already zero-extended value with SExt is still zero-extension
    // whenever `src` strictly widened its input (so MSB of `src` is known to be 0).
    if (op == Op::SExt && src->op == Op::ZExt && src->args.size() == 1 &&
        src->args[0]->sort.width < sw) {
        return simplifyResize(Op::ZExt, targetSort, src->args[0]);
    }

    return interner_.make(op, targetSort, {src});
}

ExprPtr IrSimplifier::simplifyExtract(const ExprPtr& src, uint32_t hi, uint32_t lo) {
    if (!src || !src->sort.isBV() || lo > hi || hi >= src->sort.width)
        return interner_.makeExtract(src, hi, lo);

    const uint32_t outW = hi - lo + 1;

    if (lo == 0 && outW == src->sort.width) {
        if (!src->sort.isSigned)
            return src;
        return simplifyResize(Op::ZExt, Sort::bv(outW, false), src);
    }

    if (src->op == Op::ConstBV) {
        std::vector<bool> sub(outW, false);
        for (uint32_t i = 0; i < outW; ++i)
            sub[i] = src->bits()[lo + i];
        return interner_.makeBV(std::move(sub), false);
    }

    if (src->op == Op::Extract && src->args.size() == 1)
        return simplifyExtract(src->args[0], src->lo() + hi, src->lo() + lo);

    if (src->op == Op::Concat && !src->args.empty()) {
        std::vector<ExprPtr> pieces;
        uint32_t curHi = src->sort.width;
        for (const auto& part : src->args) {
            uint32_t pw = part->sort.width;
            uint32_t partLo = curHi - pw;
            uint32_t partHi = curHi - 1;
            curHi = partLo;
            if (partHi < lo || partLo > hi)
                continue;
            uint32_t subLo = (lo > partLo) ? (lo - partLo) : 0;
            uint32_t subHi = (hi < partHi) ? (hi - partLo) : (pw - 1);
            pieces.push_back(simplifyExtract(part, subHi, subLo));
        }
        if (pieces.size() == 1)
            return pieces[0];
        if (!pieces.empty()) {
            // Merge adjacent ConstBV pieces.
            std::vector<ExprPtr> merged;
            for (auto& p : pieces) {
                if (!merged.empty() && merged.back()->op == Op::ConstBV && p->op == Op::ConstBV) {
                    std::vector<bool> combined = p->bits();
                    combined.insert(combined.end(), merged.back()->bits().begin(),
                                    merged.back()->bits().end());
                    merged.back() = interner_.makeBV(std::move(combined), false);
                } else {
                    merged.push_back(std::move(p));
                }
            }
            if (merged.size() == 1)
                return merged[0];
            return interner_.make(Op::Concat, Sort::bv(outW, false), std::move(merged));
        }
    }

    // Low-bit extract from ZExt/SExt, RealToInt bridges, or modular ops narrows cleanly.
    if (lo == 0 && (src->op == Op::ZExt || src->op == Op::SExt ||
                    src->op == Op::RealToIntTrunc || src->op == Op::RealToIntRound ||
                    isModularNarrowableOp(src->op))) {
        return narrowBV(src, Sort::bv(outW, false));
    }

    // High-bit extract from ZExt above inner width is known zero.
    if (src->op == Op::ZExt && src->args.size() == 1) {
        uint32_t iw = src->args[0]->sort.width;
        if (lo >= iw)
            return interner_.makeBV(0, outW, false);
        if (hi < iw)
            return simplifyExtract(src->args[0], hi, lo);
    }

    return interner_.makeExtract(src, hi, lo);
}

ExprPtr IrSimplifier::simplifyCompare(Op op, const ExprPtr& lhs, const ExprPtr& rhs) {
    // Structural identity on interned pointers.
    if (lhs == rhs) {
        bool holds = (op == Op::Eq || op == Op::Le || op == Op::Ge);
        return interner_.makeBV(holds ? 1 : 0, 1);
    }

    // Constant Real comparisons.
    if (lhs->op == Op::ConstReal && rhs->op == Op::ConstReal) {
        auto la = parseSmallReal(lhs->text());
        auto rb = parseSmallReal(rhs->text());
        if (la && rb) {
            if (auto c = cmpSmallRat(*la, *rb)) {
                bool res = false;
                switch (op) {
                    case Op::Eq: res = (*c == 0); break;
                    case Op::Ne: res = (*c != 0); break;
                    case Op::Lt: res = (*c < 0); break;
                    case Op::Le: res = (*c <= 0); break;
                    case Op::Gt: res = (*c > 0); break;
                    case Op::Ge: res = (*c >= 0); break;
                    default: break;
                }
                return interner_.makeBV(res ? 1 : 0, 1);
            }
        }
    }

    // Constant BV comparisons.
    if (lhs->op == Op::ConstBV && rhs->op == Op::ConstBV) {
        int c = lhs->sort.isSigned ? bvCmpSigned(lhs->bits(), rhs->bits())
                                   : bvCmpUnsigned(lhs->bits(), rhs->bits());
        bool res = false;
        switch (op) {
            case Op::Eq: res = (c == 0); break;
            case Op::Ne: res = (c != 0); break;
            case Op::Lt: res = (c < 0); break;
            case Op::Le: res = (c <= 0); break;
            case Op::Gt: res = (c > 0); break;
            case Op::Ge: res = (c >= 0); break;
            default: break;
        }
        return interner_.makeBV(res ? 1 : 0, 1);
    }

    // Narrow widened comparisons such as `zext<32>(cnt) < 32'd5` -> `cnt < 4'd5`.
    if (lhs->sort.isBV() && rhs->sort.isBV()) {
        const uint32_t W = lhs->sort.width;
        const bool isSignedCmp = lhs->sort.isSigned;

        auto tryNarrowZExtVsConst = [&](const ExprPtr& ext, const ExprPtr& cst,
                                        bool swapped) -> ExprPtr {
            if (ext->op != Op::ZExt || ext->args.size() != 1 || cst->op != Op::ConstBV)
                return nullptr;
            const ExprPtr& inner = ext->args[0];
            uint32_t iw = inner->sort.width;
            if (iw >= W)
                return nullptr; // strictly widened ensures MSB == 0
            if (!upperBitsZero(cst->bits(), iw)) {
                if (op == Op::Eq)
                    return interner_.makeBV(0, 1);
                if (op == Op::Ne)
                    return interner_.makeBV(1, 1);
                return nullptr;
            }
            Sort narrowSort = Sort::bv(iw, false);
            ExprPtr nl = narrowBV(inner, narrowSort);
            ExprPtr nr = interner_.makeBV(bvResize(cst->bits(), iw, false), false);
            return swapped ? interner_.make(op, Sort::boolean(), {std::move(nr), std::move(nl)})
                           : interner_.make(op, Sort::boolean(), {std::move(nl), std::move(nr)});
        };

        if (auto r = tryNarrowZExtVsConst(lhs, rhs, false))
            return r;
        if (auto r = tryNarrowZExtVsConst(rhs, lhs, true))
            return r;

        if (isSignedCmp) {
            auto tryNarrowSExtVsConst = [&](const ExprPtr& ext, const ExprPtr& cst,
                                            bool swapped) -> ExprPtr {
                if (ext->op != Op::SExt || ext->args.size() != 1 || cst->op != Op::ConstBV)
                    return nullptr;
                const ExprPtr& inner = ext->args[0];
                uint32_t iw = inner->sort.width;
                if (iw >= W || !upperBitsSignExtended(cst->bits(), iw))
                    return nullptr;
                Sort narrowSort = Sort::bv(iw, true);
                ExprPtr nl = narrowBV(inner, narrowSort);
                ExprPtr nr = interner_.makeBV(bvResize(cst->bits(), iw, false), true);
                return swapped
                           ? interner_.make(op, Sort::boolean(), {std::move(nr), std::move(nl)})
                           : interner_.make(op, Sort::boolean(), {std::move(nl), std::move(nr)});
            };
            if (auto r = tryNarrowSExtVsConst(lhs, rhs, false))
                return r;
            if (auto r = tryNarrowSExtVsConst(rhs, lhs, true))
                return r;
        }

        // Narrow `ZExt(W, a) <op> ZExt(W, b)` when a and b have the same width < W.
        if (lhs->op == Op::ZExt && rhs->op == Op::ZExt && lhs->args.size() == 1 &&
            rhs->args.size() == 1 && lhs->args[0]->sort.width == rhs->args[0]->sort.width &&
            lhs->args[0]->sort.width < W) {
            Sort narrowSort = Sort::bv(lhs->args[0]->sort.width, false);
            return simplifyCompare(op, narrowBV(lhs->args[0], narrowSort),
                                   narrowBV(rhs->args[0], narrowSort));
        }
        if (isSignedCmp && lhs->op == Op::SExt && rhs->op == Op::SExt && lhs->args.size() == 1 &&
            rhs->args.size() == 1 && lhs->args[0]->sort.width == rhs->args[0]->sort.width &&
            lhs->args[0]->sort.width < W) {
            Sort narrowSort = Sort::bv(lhs->args[0]->sort.width, true);
            return simplifyCompare(op, narrowBV(lhs->args[0], narrowSort),
                                   narrowBV(rhs->args[0], narrowSort));
        }
    }

    return interner_.make(op, Sort::boolean(), {lhs, rhs});
}

ExprPtr IrSimplifier::simplifyNode(Op op, Sort sort, const std::vector<ExprPtr>& args,
                                   const Expr::Payload& payload) {
    switch (op) {
        case Op::ConstBV:
        case Op::ConstReal:
        case Op::Var:
            return interner_.make(op, sort, {}, payload);

        case Op::BitNot: {
            const ExprPtr& a = args[0];
            if (a->op == Op::ConstBV)
                return interner_.makeBV(bvNot(a->bits()), sort.isSigned);
            if (a->op == Op::BitNot && a->args.size() == 1 && a->args[0]->sort == sort)
                return a->args[0];
            return interner_.make(Op::BitNot, sort, {a});
        }

        case Op::Neg: {
            const ExprPtr& a = args[0];
            if (a->op == Op::ConstBV)
                return interner_.makeBV(bvNeg(a->bits()), sort.isSigned);
            if (a->op == Op::ConstReal) {
                if (auto r = parseSmallReal(a->text())) {
                    if (auto nr = negSmallRat(*r))
                        return interner_.makeReal(formatSmallRat(*nr));
                }
            }
            if (a->op == Op::Neg && a->args.size() == 1 && a->args[0]->sort == sort)
                return a->args[0];
            if (realIsZero(a))
                return interner_.makeReal("0.0");
            return interner_.make(Op::Neg, sort, {a});
        }

        case Op::LogNot: {
            const ExprPtr& a = args[0];
            if (auto c = a->constBool())
                return interner_.makeBV(*c ? 0 : 1, 1);
            if (a->op == Op::LogNot && a->args.size() == 1 && a->args[0]->sort == Sort::boolean())
                return a->args[0];
            return interner_.make(Op::LogNot, Sort::boolean(), {a});
        }

        case Op::RedAnd: {
            const ExprPtr& a = args[0];
            if (a->op == Op::ConstBV)
                return interner_.makeBV(bvIsAllOnes(a->bits()) ? 1 : 0, 1);
            if (a->sort == Sort::boolean())
                return a;
            return interner_.make(Op::RedAnd, Sort::boolean(), {a});
        }

        case Op::RedOr: {
            const ExprPtr& a = args[0];
            if (a->op == Op::ConstBV)
                return interner_.makeBV(bvIsZero(a->bits()) ? 0 : 1, 1);
            if (a->sort == Sort::boolean())
                return a;
            return interner_.make(Op::RedOr, Sort::boolean(), {a});
        }

        case Op::RedXor: {
            const ExprPtr& a = args[0];
            if (a->op == Op::ConstBV) {
                bool parity = false;
                for (bool b : a->bits())
                    parity ^= b;
                return interner_.makeBV(parity ? 1 : 0, 1);
            }
            if (a->sort == Sort::boolean())
                return a;
            return interner_.make(Op::RedXor, Sort::boolean(), {a});
        }

        case Op::Add: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (sort.isBV()) {
                if (l->op == Op::ConstBV && r->op == Op::ConstBV)
                    return interner_.makeBV(bvAdd(l->bits(), r->bits()), sort.isSigned);
                if (l->op == Op::ConstBV && bvIsZero(l->bits()))
                    return r;
                if (r->op == Op::ConstBV && bvIsZero(r->bits()))
                    return l;
            } else if (sort.isReal()) {
                if (l->op == Op::ConstReal && r->op == Op::ConstReal) {
                    if (auto la = parseSmallReal(l->text()), rb = parseSmallReal(r->text());
                        la && rb) {
                        if (auto sum = addSmallRat(*la, *rb))
                            return interner_.makeReal(formatSmallRat(*sum));
                    }
                }
                if (realIsZero(l))
                    return r;
                if (realIsZero(r))
                    return l;
            }
            return interner_.make(Op::Add, sort, {l, r});
        }

        case Op::Sub: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (sort.isBV()) {
                if (l->op == Op::ConstBV && r->op == Op::ConstBV)
                    return interner_.makeBV(bvSub(l->bits(), r->bits()), sort.isSigned);
                if (r->op == Op::ConstBV && bvIsZero(r->bits()))
                    return l;
                if (l == r)
                    return interner_.makeBV(0, sort.width, sort.isSigned);
            } else if (sort.isReal()) {
                if (l->op == Op::ConstReal && r->op == Op::ConstReal) {
                    if (auto la = parseSmallReal(l->text()), rb = parseSmallReal(r->text());
                        la && rb) {
                        if (auto diff = subSmallRat(*la, *rb))
                            return interner_.makeReal(formatSmallRat(*diff));
                    }
                }
                if (realIsZero(r))
                    return l;
                if (l == r)
                    return interner_.makeReal("0.0");
            }
            return interner_.make(Op::Sub, sort, {l, r});
        }

        case Op::Mul: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (sort.isBV()) {
                if (l->op == Op::ConstBV && r->op == Op::ConstBV)
                    return interner_.makeBV(bvMul(l->bits(), r->bits()), sort.isSigned);
                if ((l->op == Op::ConstBV && bvIsZero(l->bits())) ||
                    (r->op == Op::ConstBV && bvIsZero(r->bits())))
                    return interner_.makeBV(0, sort.width, sort.isSigned);
                if (l->op == Op::ConstBV && bvIsOne(l->bits()))
                    return r;
                if (r->op == Op::ConstBV && bvIsOne(r->bits()))
                    return l;
            } else if (sort.isReal()) {
                if (l->op == Op::ConstReal && r->op == Op::ConstReal) {
                    if (auto la = parseSmallReal(l->text()), rb = parseSmallReal(r->text());
                        la && rb) {
                        if (auto prod = mulSmallRat(*la, *rb))
                            return interner_.makeReal(formatSmallRat(*prod));
                    }
                }
                if (realIsZero(l) || realIsZero(r))
                    return interner_.makeReal("0.0");
                if (realIsOne(l))
                    return r;
                if (realIsOne(r))
                    return l;
            }
            return interner_.make(Op::Mul, sort, {l, r});
        }

        case Op::Div: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (sort.isBV()) {
                if (r->op == Op::ConstBV && bvIsOne(r->bits()))
                    return l;
                if (l->op == Op::ConstBV && r->op == Op::ConstBV && sort.width <= 64 &&
                    !bvIsZero(r->bits())) {
                    auto ul = bvToU64(l->bits());
                    auto ur = bvToU64(r->bits());
                    if (sort.isSigned) {
                        int64_t sl = signExtend64(*ul, sort.width);
                        int64_t sr = signExtend64(*ur, sort.width);
                        if (!(sr == -1 && sl == std::numeric_limits<int64_t>::min()))
                            return interner_.makeBV(static_cast<uint64_t>(sl / sr), sort.width,
                                                    true);
                    } else {
                        return interner_.makeBV(*ul / *ur, sort.width, false);
                    }
                }
            } else if (sort.isReal()) {
                if (l->op == Op::ConstReal && r->op == Op::ConstReal) {
                    if (auto la = parseSmallReal(l->text()), rb = parseSmallReal(r->text());
                        la && rb && rb->num != 0) {
                        if (auto quot = divSmallRat(*la, *rb))
                            return interner_.makeReal(formatSmallRat(*quot));
                    }
                }
                if (realIsOne(r))
                    return l;
            }
            return interner_.make(Op::Div, sort, {l, r});
        }

        case Op::Mod: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (sort.isBV() && l->op == Op::ConstBV && r->op == Op::ConstBV && sort.width <= 64 &&
                !bvIsZero(r->bits())) {
                auto ul = bvToU64(l->bits());
                auto ur = bvToU64(r->bits());
                if (sort.isSigned) {
                    int64_t sl = signExtend64(*ul, sort.width);
                    int64_t sr = signExtend64(*ur, sort.width);
                    if (sr == -1 && sl == std::numeric_limits<int64_t>::min())
                        return interner_.makeBV(0, sort.width, true);
                    return interner_.makeBV(static_cast<uint64_t>(sl % sr), sort.width, true);
                }
                return interner_.makeBV(*ul % *ur, sort.width, false);
            }
            return interner_.make(Op::Mod, sort, {l, r});
        }

        case Op::BitAnd: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (l->op == Op::ConstBV && r->op == Op::ConstBV) {
                std::vector<bool> out(l->bits().size());
                for (size_t i = 0; i < out.size(); ++i)
                    out[i] = l->bits()[i] && r->bits()[i];
                return interner_.makeBV(std::move(out), sort.isSigned);
            }
            if ((l->op == Op::ConstBV && bvIsZero(l->bits())) ||
                (r->op == Op::ConstBV && bvIsZero(r->bits())))
                return interner_.makeBV(0, sort.width, sort.isSigned);
            if (l->op == Op::ConstBV && bvIsAllOnes(l->bits()))
                return r;
            if (r->op == Op::ConstBV && bvIsAllOnes(r->bits()))
                return l;
            if (l == r)
                return l;
            return interner_.make(Op::BitAnd, sort, {l, r});
        }

        case Op::BitOr: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (l->op == Op::ConstBV && r->op == Op::ConstBV) {
                std::vector<bool> out(l->bits().size());
                for (size_t i = 0; i < out.size(); ++i)
                    out[i] = l->bits()[i] || r->bits()[i];
                return interner_.makeBV(std::move(out), sort.isSigned);
            }
            if (l->op == Op::ConstBV && bvIsZero(l->bits()))
                return r;
            if (r->op == Op::ConstBV && bvIsZero(r->bits()))
                return l;
            if (l->op == Op::ConstBV && bvIsAllOnes(l->bits()))
                return l;
            if (r->op == Op::ConstBV && bvIsAllOnes(r->bits()))
                return r;
            if (l == r)
                return l;
            return interner_.make(Op::BitOr, sort, {l, r});
        }

        case Op::BitXor: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (l->op == Op::ConstBV && r->op == Op::ConstBV) {
                std::vector<bool> out(l->bits().size());
                for (size_t i = 0; i < out.size(); ++i)
                    out[i] = l->bits()[i] != r->bits()[i];
                return interner_.makeBV(std::move(out), sort.isSigned);
            }
            if (l->op == Op::ConstBV && bvIsZero(l->bits()))
                return r;
            if (r->op == Op::ConstBV && bvIsZero(r->bits()))
                return l;
            if (l == r)
                return interner_.makeBV(0, sort.width, sort.isSigned);
            return interner_.make(Op::BitXor, sort, {l, r});
        }

        case Op::Shl:
        case Op::LShr:
        case Op::AShr: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (r->op == Op::ConstBV && bvIsZero(r->bits()))
                return l;
            if (l->op == Op::ConstBV && r->op == Op::ConstBV) {
                // IEEE 1800 §11.4.10: full-width unsigned shift count; saturate when >= l.width,
                // and only sign-fill `AShr` when LHS is signed.
                const uint32_t w = l->sort.width;
                const auto& rBits = r->bits();
                uint64_t shift = w;
                bool overflow = false;
                uint64_t acc = 0;
                for (size_t i = 0; i < rBits.size(); ++i) {
                    if (rBits[i]) {
                        if (i >= 32) {
                            overflow = true;
                            break;
                        }
                        acc |= (uint64_t{1} << i);
                    }
                }
                if (!overflow && acc < w)
                    shift = acc;
                bool signFill =
                    (op == Op::AShr) && l->sort.isSigned && !l->bits().empty() && l->bits().back();
                std::vector<bool> out(w, signFill);
                if (op == Op::Shl) {
                    std::fill(out.begin(), out.end(), false);
                    for (uint32_t i = 0; i < w; ++i) {
                        if (i >= shift)
                            out[i] = l->bits()[i - shift];
                    }
                } else {
                    for (uint32_t i = 0; i < w; ++i) {
                        if (i + shift < w)
                            out[i] = l->bits()[i + shift];
                    }
                }
                return interner_.makeBV(std::move(out), sort.isSigned);
            }
            return interner_.make(op, sort, {l, r});
        }

        case Op::Eq:
        case Op::Ne:
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge:
            return simplifyCompare(op, args[0], args[1]);

        case Op::LogAnd: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (auto c = l->constBool())
                return *c ? r : interner_.makeBV(0, 1);
            if (auto c = r->constBool())
                return *c ? l : interner_.makeBV(0, 1);
            if (l == r)
                return l;
            return interner_.make(Op::LogAnd, Sort::boolean(), {l, r});
        }

        case Op::LogOr: {
            const ExprPtr& l = args[0];
            const ExprPtr& r = args[1];
            if (auto c = l->constBool())
                return *c ? interner_.makeBV(1, 1) : r;
            if (auto c = r->constBool())
                return *c ? interner_.makeBV(1, 1) : l;
            if (l == r)
                return l;
            return interner_.make(Op::LogOr, Sort::boolean(), {l, r});
        }

        case Op::Ite: {
            ExprPtr c = args[0];
            ExprPtr t = args[1];
            ExprPtr f = args[2];
            if (auto k = c->constBool())
                return *k ? t : f;
            if (c->op == Op::LogNot && c->args.size() == 1 && c->args[0]->sort == Sort::boolean()) {
                c = c->args[0];
                std::swap(t, f);
            }
            if (t == f)
                return t;
            if (t->op == Op::Ite && t->args[0] == c)
                t = t->args[1];
            if (f->op == Op::Ite && f->args[0] == c)
                f = f->args[2];
            if (isSimpleCondAtom(c)) {
                t = pruneNestedIte(t, c, true, 4);
                f = pruneNestedIte(f, c, false, 4);
            }
            if (t == f)
                return t;
            if (c->sort == Sort::boolean() && sort == Sort::boolean()) {
                auto tb = t->constBool();
                auto fb = f->constBool();
                if (tb && fb) {
                    if (*tb && !*fb)
                        return c;
                    if (!*tb && *fb)
                        return simplifyNode(Op::LogNot, Sort::boolean(), {c});
                }
            }
            // Reduce `ite(cond_tree(cc), ite(cc, t1, t2), f)` when the outer boolean
            // condition splits on the exact same guard `cc` as `t`.
            if (t->op == Op::Ite) {
                const ExprPtr& cc = t->args[0];
                auto mkInnerIte = [&](ExprPtr ic, ExprPtr it, ExprPtr iff) {
                    return simplifyNode(Op::Ite, sort,
                                        {std::move(ic), std::move(it), std::move(iff)});
                };
                if (c->op == Op::Ite && c->args[0] == cc) {
                    auto ct = c->args[1]->constBool();
                    auto cf = c->args[2]->constBool();
                    if (ct && *ct)
                        return mkInnerIte(cc, t->args[1], mkInnerIte(c->args[2], t->args[2], f));
                    if (cf && *cf)
                        return mkInnerIte(cc, mkInnerIte(c->args[1], t->args[1], f), t->args[2]);
                    if (cf && !*cf)
                        return mkInnerIte(cc, mkInnerIte(c->args[1], t->args[1], f), f);
                    if (ct && !*ct)
                        return mkInnerIte(cc, f, mkInnerIte(c->args[2], t->args[2], f));
                } else if (c->op == Op::LogOr && c->args[0] == cc) {
                    return mkInnerIte(cc, t->args[1], mkInnerIte(c->args[1], t->args[2], f));
                } else if (c->op == Op::LogAnd && c->args[0] == cc) {
                    return mkInnerIte(cc, mkInnerIte(c->args[1], t->args[1], f), f);
                }
            }
            // Factor conditional accumulators `ite(c, x + y, x)` -> `x + ite(c, y, 0)`.
            auto mkZero = [&]() -> ExprPtr {
                return sort.isReal() ? interner_.makeReal("0.0")
                                     : interner_.makeBV(0, sort.width, sort.isSigned);
            };
            if (!f->isConst() && (t->op == Op::Add || t->op == Op::Sub) && t->args.size() == 2) {
                if (t->args[0] == f) {
                    ExprPtr delta = simplifyNode(Op::Ite, sort, {c, t->args[1], mkZero()});
                    return simplifyNode(t->op, sort, {f, std::move(delta)});
                }
                if (t->op == Op::Add && t->args[1] == f) {
                    ExprPtr delta = simplifyNode(Op::Ite, sort, {c, t->args[0], mkZero()});
                    return simplifyNode(Op::Add, sort, {f, std::move(delta)});
                }
            }
            if (!t->isConst() && (f->op == Op::Add || f->op == Op::Sub) && f->args.size() == 2) {
                if (f->args[0] == t) {
                    ExprPtr delta = simplifyNode(Op::Ite, sort, {c, mkZero(), f->args[1]});
                    return simplifyNode(f->op, sort, {t, std::move(delta)});
                }
                if (f->op == Op::Add && f->args[1] == t) {
                    ExprPtr delta = simplifyNode(Op::Ite, sort, {c, mkZero(), f->args[0]});
                    return simplifyNode(Op::Add, sort, {t, std::move(delta)});
                }
            }
            return interner_.make(Op::Ite, sort, {std::move(c), std::move(t), std::move(f)});
        }

        case Op::Concat: {
            std::vector<ExprPtr> flat;
            for (const auto& a : args) {
                if (a->op == Op::Concat) {
                    for (const auto& sub : a->args)
                        flat.push_back(sub);
                } else {
                    flat.push_back(a);
                }
            }
            // Merge adjacent ConstBV operands (args are MSB-first, bits are LSB-first).
            std::vector<ExprPtr> merged;
            for (auto& p : flat) {
                if (!merged.empty() && merged.back()->op == Op::ConstBV && p->op == Op::ConstBV) {
                    std::vector<bool> combined = p->bits();
                    combined.insert(combined.end(), merged.back()->bits().begin(),
                                    merged.back()->bits().end());
                    merged.back() = interner_.makeBV(std::move(combined), false);
                } else {
                    merged.push_back(std::move(p));
                }
            }
            if (merged.size() == 1) {
                if (merged[0]->sort == sort)
                    return merged[0];
                if (merged[0]->op == Op::ConstBV)
                    return interner_.makeBV(merged[0]->bits(), sort.isSigned);
                return simplifyResize(Op::ZExt, sort, merged[0]);
            }
            return interner_.make(Op::Concat, sort, std::move(merged));
        }

        case Op::Extract: {
            const auto& sl = std::get<SliceRange>(payload);
            return simplifyExtract(args[0], sl.hi, sl.lo);
        }

        case Op::ZExt:
        case Op::SExt:
            return simplifyResize(op, sort, args[0]);

        case Op::IntToReal: {
            const ExprPtr& a = args[0];
            if (a->op == Op::ConstBV && a->sort.width <= 63) {
                auto u = bvToU64(a->bits());
                if (a->sort.isSigned) {
                    int64_t sv = signExtend64(*u, a->sort.width);
                    return interner_.makeReal(std::to_string(sv) + ".0");
                }
                return interner_.makeReal(std::to_string(*u) + ".0");
            }
            return interner_.make(Op::IntToReal, Sort::real(), {a});
        }

        case Op::RealToIntRound:
        case Op::RealToIntTrunc:
            return interner_.make(op, sort, {args[0]});
    }

    return interner_.make(op, sort, args, payload);
}

ExprPtr IrSimplifier::pruneNestedIte(const ExprPtr& e, const ExprPtr& cond, bool assumedVal,
                                     int depthLimit) {
    if (!e || depthLimit <= 0)
        return e;
    if (e == cond)
        return interner_.makeBV(assumedVal ? 1 : 0, 1);
    if (e->op == Op::Ite && e->args.size() == 3 && e->args[0] == cond)
        return pruneNestedIte(assumedVal ? e->args[1] : e->args[2], cond, assumedVal, depthLimit);
    if (e->args.empty())
        return e;

    bool changed = false;
    std::vector<ExprPtr> newArgs;
    newArgs.reserve(e->args.size());
    for (const auto& a : e->args) {
        ExprPtr na = pruneNestedIte(a, cond, assumedVal, depthLimit - 1);
        if (na != a)
            changed = true;
        newArgs.push_back(std::move(na));
    }
    if (!changed)
        return e;
    return simplifyNode(e->op, e->sort, newArgs, e->payload);
}

ExprPtr IrSimplifier::simplify(const ExprPtr& e) {
    if (!e)
        return nullptr;
    if (auto it = cache_.find(e.get()); it != cache_.end())
        return it->second;

    std::vector<ExprPtr> simpArgs;
    simpArgs.reserve(e->args.size());
    for (const auto& a : e->args)
        simpArgs.push_back(simplify(a));

    ExprPtr res = simplifyNode(e->op, e->sort, simpArgs, e->payload);
    cache_.emplace(e.get(), res);
    return res;
}

void IrSimplifier::simplify(TransitionSystem& ts) {
    for (auto& sig : ts.signals) {
        if (sig.def)
            sig.def = simplify(sig.def);
        if (sig.init)
            sig.init = simplify(sig.init);
        if (sig.next)
            sig.next = simplify(sig.next);
    }
    for (auto& prop : ts.properties) {
        if (prop.cond)
            prop.cond = simplify(prop.cond);
        if (prop.enable)
            prop.enable = simplify(prop.enable);
        if (prop.antecedent)
            prop.antecedent = simplify(prop.antecedent);
    }
}

void simplify(TransitionSystem& ts) {
    IrSimplifier simplifier;
    simplifier.simplify(ts);
}

void keepSignals(TransitionSystem& ts, const std::vector<bool>& keep) {
    if (std::find(keep.begin(), keep.end(), false) == keep.end())
        return;
    std::vector<std::optional<SignalId>> newId(ts.signals.size());
    TransitionSystem out;
    out.top = std::move(ts.top);
    out.warnings = std::move(ts.warnings);
    out.eventDriven = ts.eventDriven;
    out.properties = std::move(ts.properties);
    for (SignalId id = 0; id < ts.signals.size(); ++id) {
        if (keep.at(id))
            newId[id] = out.addSignal(std::move(ts.signals[id]));
    }

    std::unordered_map<const Expr*, ExprPtr> memo;
    auto remap = [&](auto& self, const ExprPtr& e) -> ExprPtr {
        if (!e || e->isConst())
            return e;
        if (auto it = memo.find(e.get()); it != memo.end())
            return it->second;
        ExprPtr res = e;
        if (e->op == Op::Var) {
            const auto& id = newId.at(e->var());
            if (!id)
                throw std::logic_error("reference to a removed signal");
            res = mkVar(*id, e->sort);
        } else {
            std::vector<ExprPtr> args;
            args.reserve(e->args.size());
            bool changed = false;
            for (const auto& a : e->args) {
                args.push_back(self(self, a));
                changed = changed || args.back() != a;
            }
            if (changed) {
                auto node = std::make_shared<Expr>(*e);
                node->args = std::move(args);
                res = std::move(node);
            }
        }
        memo.emplace(e.get(), res);
        return res;
    };
    std::vector<ExprPtr> originals; // `memo` is keyed by address: keep the old nodes alive
    auto update = [&](ExprPtr& e) {
        originals.push_back(e);
        e = remap(remap, e);
    };
    for (auto& sig : out.signals) {
        update(sig.def);
        update(sig.next);
        update(sig.init);
    }
    for (auto& prop : out.properties) {
        update(prop.cond);
        update(prop.enable);
        update(prop.antecedent);
    }
    ts = std::move(out);
}

} // namespace formalrnm::ir
