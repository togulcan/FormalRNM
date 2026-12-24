// SPDX-License-Identifier: MIT
//
// Independent Verification Audit Suite for FormalRNM:
//   1. Z3-free arbitrary-precision concrete IR evaluator (BigInt / BigRat / BitVec)
//      that replays every FAIL counterexample, COVERED witness, and vacuity trigger
//      witness against the TransitionSystem IR without touching Z3.
//   2. Metamorphic cross-checks across all 40 SV-RNM designs:
//      - BMC (COI=ON) == BMC (COI=OFF) (status + exact failCycle)
//      - k-Induction (COI=ON) == k-Induction (COI=OFF)
//      - k-Induction PROVEN => deeper BMC never FAILs
//      - BMC FAIL/COVERED at cycle t => k-Induction FAIL/COVERED at cycle t
//   3. Global assumption consistency & vacuity audit across all 40 SV-RNM designs.

#include "bmc.hpp"
#include "convert.hpp"
#include "frontend.hpp"
#include "ir.hpp"

#include <slang/ast/EvalContext.h>
#include <slang/ast/Expression.h>
#include <slang/ast/expressions/AssignmentExpressions.h>
#include <slang/ast/expressions/MiscExpressions.h>
#include <slang/ast/symbols/InstanceSymbols.h>
#include <slang/ast/symbols/MemberSymbols.h>
#include <slang/numeric/ConstantValue.h>
#include <slang/numeric/SVInt.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <atomic>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <exception>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <thread>
#include <tuple>
#include <vector>

// Read by LeakSanitizer, unused in other builds. Suppresses one leak in Z3 (4.16.0, and master as
// of 2026-12-24): when a time limit expires in `spacer::context::create_children`
// (src/muz/spacer/spacer_context.cpp), the exception skips the `dealloc(deriv)` for the
// `derivation` that it has allocated but not yet handed to `kid->set_derivation(deriv)`.
// No upstream issue was found for it; it is not the leak of Z3 PR #10199. Remove this once Z3
// holds `deriv` in a `scoped_ptr`.
//
// It matches only with the ASAN_OPTIONS that tests/CMakeLists.txt sets for "audit: spacer".
extern "C" const char* __lsan_default_suppressions();
extern "C" const char* __lsan_default_suppressions() {
    return "leak:spacer::context::create_children\n";
}

namespace {

using namespace formalrnm;
using namespace formalrnm::ir;

// ============================================================================
// Arbitrary-precision integer (base 2^32 limbs, sign-magnitude) — Z3-free
// ============================================================================
class BigInt {
public:
    BigInt() = default;

    static BigInt fromUint64(uint64_t v) {
        BigInt r;
        if (v == 0)
            return r;
        r.limbs_.push_back(static_cast<uint32_t>(v & 0xFFFFFFFFu));
        if (v >> 32)
            r.limbs_.push_back(static_cast<uint32_t>(v >> 32));
        return r;
    }

    static BigInt fromInt64(int64_t v) {
        if (v >= 0)
            return fromUint64(static_cast<uint64_t>(v));
        uint64_t mag = static_cast<uint64_t>(-(v + 1)) + 1u;
        BigInt r = fromUint64(mag);
        r.neg_ = true;
        return r;
    }

    static BigInt fromDecimal(std::string_view s) {
        size_t i = 0;
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i])))
            ++i;
        bool neg = false;
        if (i < s.size() && (s[i] == '-' || s[i] == '+')) {
            neg = (s[i] == '-');
            ++i;
        }
        BigInt r;
        BigInt ten = fromUint64(10);
        for (; i < s.size(); ++i) {
            if (std::isspace(static_cast<unsigned char>(s[i])))
                continue;
            if (s[i] < '0' || s[i] > '9')
                throw std::runtime_error("invalid decimal integer: " + std::string(s));
            r = r * ten + fromUint64(static_cast<uint64_t>(s[i] - '0'));
        }
        if (neg && !r.isZero())
            r.neg_ = true;
        return r;
    }

    /// Converts LSB-first bit vector to BigInt (signed two's complement or unsigned).
    static BigInt fromBits(const std::vector<bool>& bitsLsbFirst, bool isSigned) {
        if (bitsLsbFirst.empty())
            return {};
        const size_t w = bitsLsbFirst.size();
        const bool isNeg = isSigned && bitsLsbFirst[w - 1];
        if (!isNeg) {
            BigInt r;
            r.limbs_.assign((w + 31) / 32, 0u);
            for (size_t i = 0; i < w; ++i) {
                if (bitsLsbFirst[i])
                    r.limbs_[i / 32] |= (uint32_t{1} << (i % 32));
            }
            r.trim();
            return r;
        }
        // Two's complement magnitude: (~bits + 1) mod 2^w.
        std::vector<bool> mag(w, false);
        bool carry = true;
        for (size_t i = 0; i < w; ++i) {
            bool inv = !bitsLsbFirst[i];
            mag[i] = inv ^ carry;
            carry = inv && carry;
        }
        BigInt r;
        r.limbs_.assign((w + 31) / 32, 0u);
        for (size_t i = 0; i < w; ++i) {
            if (mag[i])
                r.limbs_[i / 32] |= (uint32_t{1} << (i % 32));
        }
        if (carry) {
            // Exactly -2^(w-1) (e.g. 0x8000...): mag wrapped to 0, carry = 1 at bit w?
            // Actually for 1000..0: inv = 0111..1, +1 = 1000..0, carry = 0.
            // Carry is only true for all-zeros, which has isNeg == false.
        }
        r.trim();
        if (!r.isZero())
            r.neg_ = true;
        return r;
    }

    /// Converts signed/unsigned BigInt to two's-complement LSB-first bit vector of width `w`.
    std::vector<bool> toBits(uint32_t w) const {
        std::vector<bool> out(w, false);
        if (!neg_) {
            for (uint32_t i = 0; i < w; ++i)
                out[i] = getBit(i);
            return out;
        }
        // Two's complement of -|this|: (~|this| + 1) mod 2^w.
        bool carry = true;
        for (uint32_t i = 0; i < w; ++i) {
            bool inv = !getBit(i);
            out[i] = inv ^ carry;
            carry = inv && carry;
        }
        return out;
    }

    bool isZero() const { return limbs_.empty(); }
    bool isNeg() const { return neg_; }

    BigInt abs() const {
        BigInt r = *this;
        r.neg_ = false;
        return r;
    }

    BigInt operator-() const {
        BigInt r = *this;
        if (!r.isZero())
            r.neg_ = !r.neg_;
        return r;
    }

    size_t bitLength() const {
        if (limbs_.empty())
            return 0;
        uint32_t top = limbs_.back();
        size_t bits = (limbs_.size() - 1) * 32;
        while (top > 0) {
            ++bits;
            top >>= 1;
        }
        return bits;
    }

    bool getBit(size_t idx) const {
        size_t limb = idx / 32;
        if (limb >= limbs_.size())
            return false;
        return ((limbs_[limb] >> (idx % 32)) & 1u) != 0;
    }

    void setBit(size_t idx) {
        size_t limb = idx / 32;
        if (limb >= limbs_.size())
            limbs_.resize(limb + 1, 0u);
        limbs_[limb] |= (uint32_t{1} << (idx % 32));
    }

    static int cmpAbs(const BigInt& a, const BigInt& b) {
        if (a.limbs_.size() != b.limbs_.size())
            return a.limbs_.size() < b.limbs_.size() ? -1 : 1;
        for (size_t i = a.limbs_.size(); i-- > 0;) {
            if (a.limbs_[i] != b.limbs_[i])
                return a.limbs_[i] < b.limbs_[i] ? -1 : 1;
        }
        return 0;
    }

    static int cmp(const BigInt& a, const BigInt& b) {
        if (a.neg_ != b.neg_)
            return a.neg_ ? -1 : 1;
        int c = cmpAbs(a, b);
        return a.neg_ ? -c : c;
    }

    bool operator==(const BigInt& o) const { return neg_ == o.neg_ && limbs_ == o.limbs_; }
    bool operator!=(const BigInt& o) const { return !(*this == o); }
    bool operator<(const BigInt& o) const { return cmp(*this, o) < 0; }
    bool operator<=(const BigInt& o) const { return cmp(*this, o) <= 0; }
    bool operator>(const BigInt& o) const { return cmp(*this, o) > 0; }
    bool operator>=(const BigInt& o) const { return cmp(*this, o) >= 0; }

    static BigInt addAbs(const BigInt& a, const BigInt& b) {
        BigInt r;
        size_t n = std::max(a.limbs_.size(), b.limbs_.size());
        r.limbs_.resize(n, 0u);
        uint64_t carry = 0;
        for (size_t i = 0; i < n; ++i) {
            uint64_t av = i < a.limbs_.size() ? a.limbs_[i] : 0u;
            uint64_t bv = i < b.limbs_.size() ? b.limbs_[i] : 0u;
            uint64_t sum = av + bv + carry;
            r.limbs_[i] = static_cast<uint32_t>(sum & 0xFFFFFFFFu);
            carry = sum >> 32;
        }
        if (carry)
            r.limbs_.push_back(static_cast<uint32_t>(carry));
        r.trim();
        return r;
    }

    // Precondition: |a| >= |b|.
    static BigInt subAbs(const BigInt& a, const BigInt& b) {
        BigInt r;
        r.limbs_.resize(a.limbs_.size(), 0u);
        int64_t borrow = 0;
        for (size_t i = 0; i < a.limbs_.size(); ++i) {
            int64_t av = static_cast<int64_t>(a.limbs_[i]);
            int64_t bv = i < b.limbs_.size() ? static_cast<int64_t>(b.limbs_[i]) : 0;
            int64_t diff = av - bv - borrow;
            if (diff < 0) {
                diff += (int64_t{1} << 32);
                borrow = 1;
            } else {
                borrow = 0;
            }
            r.limbs_[i] = static_cast<uint32_t>(diff);
        }
        r.trim();
        return r;
    }

    BigInt operator+(const BigInt& o) const {
        if (neg_ == o.neg_) {
            BigInt r = addAbs(*this, o);
            r.neg_ = !r.isZero() && neg_;
            return r;
        }
        int c = cmpAbs(*this, o);
        if (c == 0)
            return {};
        if (c > 0) {
            BigInt r = subAbs(*this, o);
            r.neg_ = !r.isZero() && neg_;
            return r;
        }
        BigInt r = subAbs(o, *this);
        r.neg_ = !r.isZero() && o.neg_;
        return r;
    }

    BigInt operator-(const BigInt& o) const { return *this + (-o); }

    BigInt operator*(const BigInt& o) const {
        if (isZero() || o.isZero())
            return {};
        BigInt r;
        r.limbs_.assign(limbs_.size() + o.limbs_.size(), 0u);
        for (size_t i = 0; i < limbs_.size(); ++i) {
            uint64_t carry = 0;
            for (size_t j = 0; j < o.limbs_.size(); ++j) {
                uint64_t prod = uint64_t(limbs_[i]) * uint64_t(o.limbs_[j]) + r.limbs_[i + j] + carry;
                r.limbs_[i + j] = static_cast<uint32_t>(prod & 0xFFFFFFFFu);
                carry = prod >> 32;
            }
            if (carry)
                r.limbs_[i + o.limbs_.size()] += static_cast<uint32_t>(carry);
        }
        r.trim();
        r.neg_ = !r.isZero() && (neg_ != o.neg_);
        return r;
    }

    void shl1() {
        uint32_t carry = 0;
        for (uint32_t& l : limbs_) {
            uint32_t nextCarry = l >> 31;
            l = (l << 1) | carry;
            carry = nextCarry;
        }
        if (carry)
            limbs_.push_back(carry);
    }

    /// Returns {quotient, remainder} for |a| / |b| (b != 0).
    static std::pair<BigInt, BigInt> divModAbs(const BigInt& a, const BigInt& b) {
        if (b.isZero())
            throw std::runtime_error("BigInt division by zero");
        BigInt absA = a.abs();
        BigInt absB = b.abs();
        if (cmpAbs(absA, absB) < 0)
            return {{}, absA};
        BigInt q;
        BigInt r;
        size_t nBits = absA.bitLength();
        for (size_t i = nBits; i-- > 0;) {
            r.shl1();
            if (absA.getBit(i)) {
                if (r.limbs_.empty())
                    r.limbs_.push_back(1u);
                else
                    r.limbs_[0] |= 1u;
            }
            if (cmpAbs(r, absB) >= 0) {
                r = subAbs(r, absB);
                q.setBit(i);
            }
        }
        q.trim();
        r.trim();
        return {q, r};
    }

    static BigInt gcd(BigInt a, BigInt b) {
        a = a.abs();
        b = b.abs();
        while (!b.isZero()) {
            auto [_, rem] = divModAbs(a, b);
            a = std::move(b);
            b = std::move(rem);
        }
        return a;
    }

    std::string toDecimal() const {
        if (isZero())
            return "0";
        BigInt cur = abs();
        BigInt ten = fromUint64(10);
        std::string digits;
        while (!cur.isZero()) {
            auto [q, r] = divModAbs(cur, ten);
            uint32_t d = r.limbs_.empty() ? 0u : r.limbs_[0];
            digits.push_back(static_cast<char>('0' + d));
            cur = std::move(q);
        }
        if (neg_)
            digits.push_back('-');
        std::reverse(digits.begin(), digits.end());
        return digits;
    }

private:
    void trim() {
        while (!limbs_.empty() && limbs_.back() == 0u)
            limbs_.pop_back();
        if (limbs_.empty())
            neg_ = false;
    }

    std::vector<uint32_t> limbs_;
    bool neg_ = false;
};

// ============================================================================
// Arbitrary-precision exact rational (num / den, den > 0, reduced) — Z3-free
// ============================================================================
class BigRat {
public:
    BigRat() : num_(BigInt::fromUint64(0)), den_(BigInt::fromUint64(1)) {}
    BigRat(BigInt n, BigInt d) : num_(std::move(n)), den_(std::move(d)) { normalize(); }
    explicit BigRat(BigInt n) : num_(std::move(n)), den_(BigInt::fromUint64(1)) {}

    /// Parses decimal ("2.52", "-0.02"), rational ("121/50", "(- 3/2)"), or integer ("0").
    static BigRat parse(std::string_view raw) {
        std::string s;
        s.reserve(raw.size());
        for (char c : raw) {
            if (!std::isspace(static_cast<unsigned char>(c)) && c != '(' && c != ')')
                s.push_back(c);
        }
        if (s.empty())
            throw std::runtime_error("empty rational text");

        auto slash = s.find('/');
        if (slash != std::string::npos) {
            BigRat lhs = parseDecimal(s.substr(0, slash));
            BigRat rhs = parseDecimal(s.substr(slash + 1));
            return lhs / rhs;
        }
        return parseDecimal(s);
    }

    bool isZero() const { return num_.isZero(); }
    const BigInt& num() const { return num_; }
    const BigInt& den() const { return den_; }

    BigRat operator-() const { return BigRat(-num_, den_); }
    BigRat operator+(const BigRat& o) const {
        return BigRat(num_ * o.den_ + o.num_ * den_, den_ * o.den_);
    }
    BigRat operator-(const BigRat& o) const {
        return BigRat(num_ * o.den_ - o.num_ * den_, den_ * o.den_);
    }
    BigRat operator*(const BigRat& o) const { return BigRat(num_ * o.num_, den_ * o.den_); }
    BigRat operator/(const BigRat& o) const {
        if (o.isZero())
            throw std::runtime_error("BigRat division by zero");
        return BigRat(num_ * o.den_, den_ * o.num_);
    }

    bool operator==(const BigRat& o) const { return num_ == o.num_ && den_ == o.den_; }
    bool operator!=(const BigRat& o) const { return !(*this == o); }
    bool operator<(const BigRat& o) const { return num_ * o.den_ < o.num_ * den_; }
    bool operator<=(const BigRat& o) const { return num_ * o.den_ <= o.num_ * den_; }
    bool operator>(const BigRat& o) const { return num_ * o.den_ > o.num_ * den_; }
    bool operator>=(const BigRat& o) const { return num_ * o.den_ >= o.num_ * den_; }

    /// IEEE 1800 `$rtoi`: truncate toward zero.
    BigInt truncToInt() const {
        auto [q, _] = BigInt::divModAbs(num_, den_);
        return num_.isNeg() ? -q : q;
    }

    /// IEEE 1800 implicit real->int: round half away from zero.
    BigInt roundHalfAwayFromZero() const {
        auto [q, rem] = BigInt::divModAbs(num_, den_);
        if (rem + rem >= den_)
            q = q + BigInt::fromUint64(1);
        return num_.isNeg() ? -q : q;
    }

    std::string str() const {
        if (den_ == BigInt::fromUint64(1))
            return num_.toDecimal();
        return num_.toDecimal() + "/" + den_.toDecimal();
    }

private:
    static BigRat parseDecimal(std::string_view s) {
        if (s.empty())
            throw std::runtime_error("empty decimal");
        bool neg = false;
        size_t pos = 0;
        if (s[pos] == '-' || s[pos] == '+') {
            neg = (s[pos] == '-');
            ++pos;
        }
        std::string_view body = s.substr(pos);
        auto dot = body.find('.');
        if (dot == std::string::npos) {
            BigInt v = BigInt::fromDecimal(body);
            return BigRat(neg ? -v : v);
        }
        std::string digits(body.substr(0, dot));
        std::string frac(body.substr(dot + 1));
        digits += frac;
        BigInt num = BigInt::fromDecimal(digits);
        BigInt den = BigInt::fromUint64(1);
        BigInt ten = BigInt::fromUint64(10);
        for (size_t i = 0; i < frac.size(); ++i)
            den = den * ten;
        return BigRat(neg ? -num : num, std::move(den));
    }

    void normalize() {
        if (den_.isZero())
            throw std::runtime_error("zero denominator in BigRat");
        if (den_.isNeg()) {
            num_ = -num_;
            den_ = -den_;
        }
        if (num_.isZero()) {
            den_ = BigInt::fromUint64(1);
            return;
        }
        BigInt g = BigInt::gcd(num_, den_);
        if (g > BigInt::fromUint64(1)) {
            num_ = (num_.isNeg() ? -BigInt::divModAbs(num_, g).first
                                 : BigInt::divModAbs(num_, g).first);
            den_ = BigInt::divModAbs(den_, g).first;
        }
    }

    BigInt num_;
    BigInt den_;
};

// ============================================================================
// Concrete Z3-free IR evaluator & trace validator
// ============================================================================
struct ExactVal {
    Sort sort;
    std::vector<bool> bits; ///< LSB-first for BitVec.
    BigRat real;            ///< Exact rational for Real.

    static ExactVal bv(std::vector<bool> lsbBits, bool isSigned) {
        ExactVal v;
        v.sort = Sort::bv(static_cast<uint32_t>(lsbBits.size()), isSigned);
        v.bits = std::move(lsbBits);
        return v;
    }

    static ExactVal boolean(bool b) { return bv(std::vector<bool>{b}, false); }

    static ExactVal makeReal(BigRat r) {
        ExactVal v;
        v.sort = Sort::real();
        v.real = std::move(r);
        return v;
    }

    static ExactVal fromTraceValue(const TraceValue& tv, const Sort& sort) {
        if (sort.isReal())
            return makeReal(BigRat::parse(tv.rational));
        std::vector<bool> lsb(sort.width, false);
        // TraceValue::bits is MSB-first.
        for (uint32_t i = 0; i < sort.width && i < tv.bits.size(); ++i)
            lsb[i] = (tv.bits[tv.bits.size() - 1 - i] == '1');
        return bv(std::move(lsb), sort.isSigned);
    }

    bool toBool() const {
        if (sort.isReal())
            return !real.isZero();
        for (bool b : bits) {
            if (b)
                return true;
        }
        return false;
    }

    bool valueEquals(const ExactVal& o) const {
        if (sort.kind != o.sort.kind)
            return false;
        if (sort.isReal())
            return real == o.real;
        return bits == o.bits;
    }

    std::string str() const {
        if (sort.isReal())
            return real.str();
        std::string s = std::to_string(bits.size()) + "'b";
        for (size_t i = bits.size(); i-- > 0;)
            s.push_back(bits[i] ? '1' : '0');
        return s;
    }
};

class TraceValidator {
public:
    explicit TraceValidator(const TransitionSystem& ts) : ts_(ts) {}

    /// Evaluates an IR expression concretely at `cycle` using `row.values`.
    /// Returns `std::nullopt` only if a runtime division/modulo by zero occurred
    /// (uninterpreted in SMT-LIB).
    std::optional<ExactVal> eval(const ExprPtr& e, const TraceCycle& row) const {
        if (!e)
            return ExactVal::boolean(true);

        switch (e->op) {
            case Op::ConstBV:
                return ExactVal::bv(e->bits(), e->sort.isSigned);

            case Op::ConstReal:
                return ExactVal::makeReal(BigRat::parse(e->text()));

            case Op::Var: {
                if (e->var() >= row.values.size())
                    throw std::runtime_error("signal id out of range in trace");
                return ExactVal::fromTraceValue(row.values[e->var()], ts_.signals[e->var()].sort);
            }

            case Op::LogNot: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                return ExactVal::boolean(!a->toBool());
            }
            case Op::BitNot: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                std::vector<bool> out(a->bits.size());
                for (size_t i = 0; i < out.size(); ++i)
                    out[i] = !a->bits[i];
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }
            case Op::Neg: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                if (e->sort.isReal())
                    return ExactVal::makeReal(-a->real);
                BigInt v = BigInt::fromBits(a->bits, a->sort.isSigned);
                return ExactVal::bv((-v).toBits(e->sort.width), e->sort.isSigned);
            }
            case Op::RedAnd: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                bool all1 = true;
                for (bool b : a->bits)
                    all1 = all1 && b;
                return ExactVal::boolean(all1);
            }
            case Op::RedOr: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                return ExactVal::boolean(a->toBool());
            }
            case Op::RedXor: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                bool p = false;
                for (bool b : a->bits)
                    p = p ^ b;
                return ExactVal::boolean(p);
            }

            case Op::LogAnd: {
                auto l = eval(e->args[0], row);
                if (l && !l->toBool())
                    return ExactVal::boolean(false);
                auto r = eval(e->args[1], row);
                if (r && !r->toBool())
                    return ExactVal::boolean(false);
                if (!l || !r)
                    return std::nullopt;
                return ExactVal::boolean(true);
            }
            case Op::LogOr: {
                auto l = eval(e->args[0], row);
                if (l && l->toBool())
                    return ExactVal::boolean(true);
                auto r = eval(e->args[1], row);
                if (r && r->toBool())
                    return ExactVal::boolean(true);
                if (!l || !r)
                    return std::nullopt;
                return ExactVal::boolean(false);
            }

            case Op::Ite: {
                auto c = eval(e->args[0], row);
                if (!c)
                    return std::nullopt;
                return eval(c->toBool() ? e->args[1] : e->args[2], row);
            }

            case Op::Add:
            case Op::Sub:
            case Op::Mul:
            case Op::Div:
            case Op::Mod: {
                auto l = eval(e->args[0], row);
                auto r = eval(e->args[1], row);
                if (!l || !r)
                    return std::nullopt;
                if (e->sort.isReal()) {
                    if (e->op == Op::Add) return ExactVal::makeReal(l->real + r->real);
                    if (e->op == Op::Sub) return ExactVal::makeReal(l->real - r->real);
                    if (e->op == Op::Mul) return ExactVal::makeReal(l->real * r->real);
                    if (e->op == Op::Div) {
                        if (r->real.isZero())
                            return std::nullopt;
                        return ExactVal::makeReal(l->real / r->real);
                    }
                    throw std::runtime_error("Mod on Real sort");
                }
                BigInt lv = BigInt::fromBits(l->bits, e->sort.isSigned);
                BigInt rv = BigInt::fromBits(r->bits, e->sort.isSigned);
                if (e->op == Op::Add)
                    return ExactVal::bv((lv + rv).toBits(e->sort.width), e->sort.isSigned);
                if (e->op == Op::Sub)
                    return ExactVal::bv((lv - rv).toBits(e->sort.width), e->sort.isSigned);
                if (e->op == Op::Mul)
                    return ExactVal::bv((lv * rv).toBits(e->sort.width), e->sort.isSigned);
                if (rv.isZero())
                    return std::nullopt;
                auto [qAbs, rAbs] = BigInt::divModAbs(lv, rv);
                if (e->op == Op::Div) {
                    BigInt q = (lv.isNeg() != rv.isNeg()) ? -qAbs : qAbs;
                    return ExactVal::bv(q.toBits(e->sort.width), e->sort.isSigned);
                }
                // Remainder has sign of dividend (Z3 srem / SV % semantics).
                BigInt rem = lv.isNeg() ? -rAbs : rAbs;
                return ExactVal::bv(rem.toBits(e->sort.width), e->sort.isSigned);
            }

            case Op::BitAnd:
            case Op::BitOr:
            case Op::BitXor: {
                auto l = eval(e->args[0], row);
                auto r = eval(e->args[1], row);
                if (!l || !r)
                    return std::nullopt;
                std::vector<bool> out(e->sort.width, false);
                for (uint32_t i = 0; i < e->sort.width; ++i) {
                    bool lb = i < l->bits.size() && l->bits[i];
                    bool rb = i < r->bits.size() && r->bits[i];
                    if (e->op == Op::BitAnd) out[i] = lb && rb;
                    else if (e->op == Op::BitOr) out[i] = lb || rb;
                    else out[i] = lb ^ rb;
                }
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }

            case Op::Shl:
            case Op::LShr:
            case Op::AShr: {
                auto l = eval(e->args[0], row);
                auto r = eval(e->args[1], row);
                if (!l || !r)
                    return std::nullopt;
                // IEEE 1800 §11.4.10: shift amount is unsigned (full width, never truncated to
                // LHS width) and `>>>` sign-fills ONLY when the left operand is signed.
                BigInt shAmt = BigInt::fromBits(r->bits, /*isSigned=*/false);
                uint32_t w = e->sort.width;
                bool isSignedArith = (e->op == Op::AShr) && e->args[0]->sort.isSigned;
                bool signBit = !l->bits.empty() && l->bits.back();
                std::vector<bool> out(w, isSignedArith ? signBit : false);
                if (shAmt < BigInt::fromUint64(w)) {
                    uint32_t shift = 0;
                    for (uint32_t i = 0; i < 32 && i < r->bits.size(); ++i) {
                        if (r->bits[i])
                            shift |= (uint32_t{1} << i);
                    }
                    if (e->op == Op::Shl) {
                        for (uint32_t i = shift; i < w; ++i)
                            out[i] = l->bits[i - shift];
                    } else {
                        for (uint32_t i = 0; i + shift < w; ++i)
                            out[i] = l->bits[i + shift];
                    }
                }
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }

            case Op::Eq:
            case Op::Ne:
            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge: {
                auto l = eval(e->args[0], row);
                auto r = eval(e->args[1], row);
                if (!l || !r)
                    return std::nullopt;
                if (e->op == Op::Eq)
                    return ExactVal::boolean(l->valueEquals(*r));
                if (e->op == Op::Ne)
                    return ExactVal::boolean(!l->valueEquals(*r));
                bool res = false;
                if (e->args[0]->sort.isReal()) {
                    if (e->op == Op::Lt) res = l->real < r->real;
                    else if (e->op == Op::Le) res = l->real <= r->real;
                    else if (e->op == Op::Gt) res = l->real > r->real;
                    else res = l->real >= r->real;
                } else {
                    bool isSigned = e->args[0]->sort.isSigned;
                    BigInt lv = BigInt::fromBits(l->bits, isSigned);
                    BigInt rv = BigInt::fromBits(r->bits, isSigned);
                    if (e->op == Op::Lt) res = lv < rv;
                    else if (e->op == Op::Le) res = lv <= rv;
                    else if (e->op == Op::Gt) res = lv > rv;
                    else res = lv >= rv;
                }
                return ExactVal::boolean(res);
            }

            case Op::Concat: {
                // args are MSB first; bits are LSB first.
                std::vector<bool> out;
                out.reserve(e->sort.width);
                for (size_t i = e->args.size(); i-- > 0;) {
                    auto p = eval(e->args[i], row);
                    if (!p)
                        return std::nullopt;
                    out.insert(out.end(), p->bits.begin(), p->bits.end());
                }
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }

            case Op::Extract: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                std::vector<bool> out(e->hi() - e->lo() + 1, false);
                for (uint32_t i = e->lo(); i <= e->hi(); ++i)
                    out[i - e->lo()] = a->bits[i];
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }

            case Op::ZExt:
            case Op::SExt: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                bool fill = (e->op == Op::SExt) && !a->bits.empty() && a->bits.back();
                std::vector<bool> out(e->sort.width, fill);
                for (uint32_t i = 0; i < e->sort.width && i < a->bits.size(); ++i)
                    out[i] = a->bits[i];
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }

            case Op::IntToReal: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                BigInt v = BigInt::fromBits(a->bits, e->args[0]->sort.isSigned);
                return ExactVal::makeReal(BigRat(v));
            }

            case Op::RealToIntTrunc: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                BigInt k = a->real.truncToInt();
                return ExactVal::bv(k.toBits(e->sort.width), e->sort.isSigned);
            }

            case Op::RealToIntRound: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                BigInt k = a->real.roundHalfAwayFromZero();
                return ExactVal::bv(k.toBits(e->sort.width), e->sort.isSigned);
            }
        }
        throw std::runtime_error("unhandled IR op in TraceValidator");
    }

    enum class TraceKind { AssertFail, CoverHit, TriggerWitness };

    /// Independently validates that `cex` satisfies every wire, state init/next,
    /// assumption, and target property condition on `ts_`. Returns empty string on
    /// success or a diagnostic message on mismatch.
    std::string validate(const Counterexample& cex, const Property& targetProp,
                         TraceKind kind) const {
        if (cex.hasUnknownSignals)
            return "trace has unknown values and cannot be replayed";
        if (cex.cycles.size() != cex.failCycle + 1)
            return "trace length mismatch: expected " + std::to_string(cex.failCycle + 1) +
                   ", got " + std::to_string(cex.cycles.size());

        for (uint32_t t = 0; t <= cex.failCycle; ++t) {
            const auto& row = cex.cycles[t];
            if (row.cycle != t)
                return "cycle index mismatch at t=" + std::to_string(t);
            if (row.values.size() != ts_.signals.size())
                return "signal count mismatch at t=" + std::to_string(t);

            // 1. Validate every Wire definition.
            for (SignalId id = 0; id < ts_.signals.size(); ++id) {
                const auto& sig = ts_.signals[id];
                if (sig.kind != SignalKind::Wire || !sig.def)
                    continue;
                auto expected = eval(sig.def, row);
                if (!expected)
                    continue; // div-by-zero uninterpreted in SMT
                auto actual = ExactVal::fromTraceValue(row.values[id], sig.sort);
                if (!expected->valueEquals(actual)) {
                    return "wire mismatch for '" + sig.name + "' at cycle " + std::to_string(t) +
                           ": expected " + expected->str() + ", trace has " + actual.str();
                }
            }

            // 2. Validate every State init at cycle 0.
            if (t == 0) {
                for (SignalId id = 0; id < ts_.signals.size(); ++id) {
                    const auto& sig = ts_.signals[id];
                    if (sig.kind != SignalKind::State || !sig.init)
                        continue;
                    auto expected = eval(sig.init, row);
                    if (!expected)
                        continue;
                    auto actual = ExactVal::fromTraceValue(row.values[id], sig.sort);
                    if (!expected->valueEquals(actual)) {
                        return "state init mismatch for '" + sig.name + "': expected " +
                               expected->str() + ", trace has " + actual.str();
                    }
                }
            }

            // 3. Validate every State transition t -> t+1.
            if (t < cex.failCycle) {
                const auto& nextRow = cex.cycles[t + 1];
                for (SignalId id = 0; id < ts_.signals.size(); ++id) {
                    const auto& sig = ts_.signals[id];
                    if (sig.kind != SignalKind::State || !sig.next)
                        continue;
                    auto expected = eval(sig.next, row);
                    if (!expected)
                        continue;
                    auto actual = ExactVal::fromTraceValue(nextRow.values[id], sig.sort);
                    if (!expected->valueEquals(actual)) {
                        return "state next mismatch for '" + sig.name + "' at cycle " +
                               std::to_string(t) + "->" + std::to_string(t + 1) + ": expected " +
                               expected->str() + ", trace has " + actual.str();
                    }
                }
            }

            // 4. Validate every Assume property holds at cycle t.
            for (const auto* a : ts_.assumes()) {
                auto en = a->enable ? eval(a->enable, row) : std::optional<ExactVal>(ExactVal::boolean(true));
                if (en && !en->toBool())
                    continue;
                auto cond = eval(a->cond, row);
                if (en && en->toBool() && cond && !cond->toBool()) {
                    return "assume '" + a->name + "' violated at cycle " + std::to_string(t);
                }
            }

            // 5. Validate target property behavior at cycle t.
            auto en = targetProp.enable ? eval(targetProp.enable, row)
                                        : std::optional<ExactVal>(ExactVal::boolean(true));
            auto ant = targetProp.antecedent ? eval(targetProp.antecedent, row)
                                             : std::optional<ExactVal>(ExactVal::boolean(true));
            auto cond = eval(targetProp.cond, row);

            if (kind == TraceKind::AssertFail) {
                bool violated = en && en->toBool() && cond && !cond->toBool();
                if (t < cex.failCycle && violated) {
                    return "assert '" + targetProp.name +
                           "' already violated earlier at cycle " + std::to_string(t) +
                           " (reported failCycle=" + std::to_string(cex.failCycle) + ")";
                }
                if (t == cex.failCycle && !violated) {
                    return "assert '" + targetProp.name + "' is NOT violated at reported failCycle " +
                           std::to_string(t);
                }
            } else if (kind == TraceKind::CoverHit) {
                bool hit = en && en->toBool() && ant && ant->toBool() && cond && cond->toBool();
                if (t < cex.failCycle && hit) {
                    return "cover '" + targetProp.name + "' already hit earlier at cycle " +
                           std::to_string(t) + " (reported cycle=" + std::to_string(cex.failCycle) +
                           ")";
                }
                if (t == cex.failCycle && !hit) {
                    return "cover '" + targetProp.name + "' is NOT hit at reported cycle " +
                           std::to_string(t);
                }
            } else if (kind == TraceKind::TriggerWitness) {
                bool trig = en && en->toBool() && ant && ant->toBool();
                if (t == cex.failCycle && !trig) {
                    return "vacuity trigger for '" + targetProp.name +
                           "' is NOT true at reported witness cycle " + std::to_string(t);
                }
            }
        }
        return {};
    }

private:
    const TransitionSystem& ts_;
};

std::vector<std::filesystem::path> collectAllDesigns() {
    std::vector<std::filesystem::path> files;
    for (const auto& dir :
         {std::filesystem::path(FORMALRNM_EXAMPLES_DIR),
          std::filesystem::path(FORMALRNM_REGRESSION_DESIGNS_DIR),
          std::filesystem::path(FORMALRNM_REGRESSION_DESIGNS_DIR) / "multiclock"}) {
        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".sv")
                files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

/// Designs below a `multiclock/` directory need multi-clock mode.
ConvertOptions convertOptionsFor(const std::filesystem::path& design) {
    ConvertOptions opts;
    opts.multiClock = design.parent_path().filename() == "multiclock";
    return opts;
}

const Property* findPropertyByName(const TransitionSystem& ts, const std::string& name) {
    for (const auto& p : ts.properties) {
        if (p.name == name)
            return &p;
    }
    return nullptr;
}

} // namespace

TEST_CASE("TraceValidator BigInt and BigRat exact arithmetic self-test", "[audit]") {
    CHECK(BigRat::parse("121/50") == BigRat::parse("2.42"));
    CHECK(BigRat::parse("-3/2") == BigRat::parse("-1.5"));
    CHECK(BigRat::parse("(- 3/2)") == BigRat::parse("-1.5"));

    // IEEE 1800 $rtoi truncation toward zero vs implicit round half away from zero.
    CHECK(BigRat::parse("2.5").truncToInt() == BigInt::fromInt64(2));
    CHECK(BigRat::parse("-2.5").truncToInt() == BigInt::fromInt64(-2));
    CHECK(BigRat::parse("2.5").roundHalfAwayFromZero() == BigInt::fromInt64(3));
    CHECK(BigRat::parse("-2.5").roundHalfAwayFromZero() == BigInt::fromInt64(-3));
    CHECK(BigRat::parse("-2.49").roundHalfAwayFromZero() == BigInt::fromInt64(-2));
    CHECK(BigRat::parse("-0.99").truncToInt() == BigInt::fromInt64(0));

    // Signed/unsigned bit-vector round-trip.
    auto bitsNeg5 = BigInt::fromInt64(-5).toBits(4); // 4'b1011
    CHECK(BigInt::fromBits(bitsNeg5, true) == BigInt::fromInt64(-5));
    CHECK(BigInt::fromBits(bitsNeg5, false) == BigInt::fromInt64(11));
}

TEST_CASE("Verification audit: COI invariance, BMC vs k-Induction soundness, and Z3-free trace replay across all designs",
          "[audit]") {
    auto designs = collectAllDesigns();
    REQUIRE(designs.size() >= 40);

    size_t totalPropsChecked = 0;
    size_t totalCexValidated = 0;
    size_t totalCoversValidated = 0;
    size_t totalProvenCrossChecked = 0;

    constexpr uint32_t kAuditDepth = 12;
    constexpr uint32_t kDeepCheckDepth = 18;

    // Solver runs dominate the runtime and are independent per design, so they run on a small
    // worker pool; all assertions below stay on the main thread (Catch2 is not thread-safe).
    struct DesignRun {
        TransitionSystem ts;
        CheckReport bmcOn, bmcOff, kindOn, kindOff;
        std::map<std::string, CheckReport> deep; ///< Deeper BMC for each PROVEN property.
        std::exception_ptr error;
    };
    std::vector<DesignRun> runs(designs.size());
    for (size_t d = 0; d < designs.size(); ++d) {
        INFO("Design: " << designs[d].filename().string());
        FrontendOptions fopts;
        fopts.files = {designs[d].string()};
        auto elab = elaborate(fopts);
        REQUIRE(elab.ok());
        runs[d].ts = convert(*elab.design, convertOptionsFor(designs[d]));
    }

    auto solve = [&](DesignRun& run) {
        const TransitionSystem& ts = run.ts;
        CheckOptions optBmcCoi{.depth = kAuditDepth,
                               .engine = Engine::Bmc,
                               .enableCoi = true,
                               .checkVacuity = false,
                               .jobs = 1};
        CheckOptions optBmcNoCoi{.depth = kAuditDepth,
                                 .engine = Engine::Bmc,
                                 .enableCoi = false,
                                 .checkVacuity = false,
                                 .jobs = 1};
        CheckOptions optKindCoi{.depth = kAuditDepth,
                                .engine = Engine::KInduction,
                                .enableCoi = true,
                                .checkVacuity = false,
                                .simplePath = true,
                                .jobs = 1};
        CheckOptions optKindNoCoi{.depth = kAuditDepth,
                                  .engine = Engine::KInduction,
                                  .enableCoi = false,
                                  .checkVacuity = false,
                                  .simplePath = true,
                                  .jobs = 1};

        run.bmcOn = check(ts, optBmcCoi);
        run.bmcOff = check(ts, optBmcNoCoi);
        run.kindOn = check(ts, optKindCoi);
        run.kindOff = check(ts, optKindNoCoi);
        for (const auto& r : run.kindOn.results) {
            if (r.status == CheckStatus::Proven) {
                run.deep[r.name] = check(ts, {.depth = kDeepCheckDepth,
                                              .property = r.name,
                                              .engine = Engine::Bmc,
                                              .enableCoi = true,
                                              .checkVacuity = false});
            }
        }
    };
    {
        std::atomic<size_t> nextRun{0};
        std::vector<std::jthread> pool;
        const unsigned workers = std::clamp(std::thread::hardware_concurrency(), 1u, 6u);
        for (unsigned w = 0; w < workers; ++w) {
            pool.emplace_back([&] {
                for (size_t d = nextRun++; d < runs.size(); d = nextRun++) {
                    try {
                        solve(runs[d]);
                    } catch (...) {
                        runs[d].error = std::current_exception();
                    }
                }
            });
        }
    }

    for (size_t d = 0; d < designs.size(); ++d) {
        const std::string tag = designs[d].filename().string();
        INFO("Design: " << tag);
        if (runs[d].error)
            std::rethrow_exception(runs[d].error);
        const TransitionSystem& ts = runs[d].ts;
        TraceValidator validator(ts);
        const auto& [tsUnused, bmcOn, bmcOff, kindOn, kindOff, deep, errUnused] = runs[d];

        REQUIRE(bmcOn.results.size() == bmcOff.results.size());
        REQUIRE(bmcOn.results.size() == kindOn.results.size());
        REQUIRE(kindOn.results.size() == kindOff.results.size());

        for (size_t i = 0; i < bmcOn.results.size(); ++i) {
            const auto& rBmcOn = bmcOn.results[i];
            const auto& rBmcOff = bmcOff.results[i];
            const auto& rKindOn = kindOn.results[i];
            const auto& rKindOff = kindOff.results[i];
            ++totalPropsChecked;

            INFO("Property: " << tag << "::" << rBmcOn.name);

            // 1. COI invariance for BMC (status + exact cycle).
            CHECK(rBmcOn.status == rBmcOff.status);
            if (rBmcOn.cex && rBmcOff.cex)
                CHECK(rBmcOn.cex->failCycle == rBmcOff.cex->failCycle);

            // 2. COI soundness/monotonicity for k-Induction:
            //    Fail/Covered/Unreachable must match identically (with exact fail/cover cycle).
            //    With simple-path enabled, COI pruning shrinks the state vector so `rKindOn`
            //    can prove `Proven` on properties where unpruned `rKindOff` gets bounded `Pass`
            //    (e.g., unrelated free-running counters/reals outside the cone); conversely,
            //    anything `Proven` without COI must also be `Proven` with COI.
            if (rKindOff.status == CheckStatus::Proven) {
                CHECK(rKindOn.status == CheckStatus::Proven);
            } else if (rKindOn.status == CheckStatus::Proven) {
                CHECK((rKindOff.status == CheckStatus::Proven ||
                       rKindOff.status == CheckStatus::Pass));
            } else {
                CHECK(rKindOn.status == rKindOff.status);
            }
            if (rKindOn.cex && rKindOff.cex)
                CHECK(rKindOn.cex->failCycle == rKindOff.cex->failCycle);

            // 3. Cross-engine soundness: BMC vs k-Induction.
            if (rKindOn.status == CheckStatus::Proven) {
                CHECK(rBmcOn.status == CheckStatus::Pass);
                // Cross-check every PROVEN assertion against deeper BMC!
                const CheckReport& deepRep = deep.at(rKindOn.name);
                REQUIRE(deepRep.results.size() == 1);
                CHECK(deepRep.results[0].status == CheckStatus::Pass);
                ++totalProvenCrossChecked;
            }
            if (rBmcOn.status == CheckStatus::Fail) {
                CHECK(rKindOn.status == CheckStatus::Fail);
                REQUIRE(rBmcOn.cex.has_value());
                REQUIRE(rKindOn.cex.has_value());
                CHECK(rBmcOn.cex->failCycle == rKindOn.cex->failCycle);
            }
            if (rBmcOn.status == CheckStatus::Covered) {
                CHECK(rKindOn.status == CheckStatus::Covered);
                REQUIRE(rBmcOn.cex.has_value());
                REQUIRE(rKindOn.cex.has_value());
                CHECK(rBmcOn.cex->failCycle == rKindOn.cex->failCycle);
            }

            // 4. Independent Z3-free concrete replay of BOTH COI-lifted and unpruned traces.
            const Property* prop = findPropertyByName(ts, rBmcOn.name);
            REQUIRE(prop != nullptr);

            if (rBmcOn.status == CheckStatus::Fail) {
                REQUIRE(rBmcOn.cex.has_value());
                REQUIRE(rBmcOff.cex.has_value());
                std::string errOn =
                    validator.validate(*rBmcOn.cex, *prop, TraceValidator::TraceKind::AssertFail);
                INFO("COI-lifted CEX error: " << errOn);
                CHECK(errOn.empty());

                std::string errOff =
                    validator.validate(*rBmcOff.cex, *prop, TraceValidator::TraceKind::AssertFail);
                INFO("Unpruned CEX error: " << errOff);
                CHECK(errOff.empty());
                totalCexValidated += 2;
            } else if (rBmcOn.status == CheckStatus::Covered) {
                REQUIRE(rBmcOn.cex.has_value());
                REQUIRE(rBmcOff.cex.has_value());
                std::string errOn =
                    validator.validate(*rBmcOn.cex, *prop, TraceValidator::TraceKind::CoverHit);
                INFO("COI-lifted cover witness error: " << errOn);
                CHECK(errOn.empty());

                std::string errOff =
                    validator.validate(*rBmcOff.cex, *prop, TraceValidator::TraceKind::CoverHit);
                INFO("Unpruned cover witness error: " << errOff);
                CHECK(errOff.empty());
                totalCoversValidated += 2;
            }
        }
    }

    CHECK(totalPropsChecked >= 100);
    CHECK(totalCexValidated >= 40);
    CHECK(totalCoversValidated >= 20);
    CHECK(totalProvenCrossChecked >= 30);
    std::cout << "[AUDIT SUMMARY] designs=" << designs.size()
              << " props=" << totalPropsChecked
              << " cex_replayed=" << totalCexValidated
              << " covers_replayed=" << totalCoversValidated
              << " proven_deep_checked=" << totalProvenCrossChecked << '\n';
}

TEST_CASE("Verification audit: Spacer verdicts against deep BMC, k-Induction, and trace replay",
          "[audit][spacer]") {
    const auto designs = collectAllDesigns();

    struct DesignRun {
        TransitionSystem ts;
        CheckReport spacer, kind;
        std::map<std::string, CheckReport> deep; ///< BMC for each property proven by Spacer.
        std::exception_ptr error;
    };
    std::vector<DesignRun> runs(designs.size());
    for (size_t d = 0; d < designs.size(); ++d) {
        FrontendOptions fopts;
        fopts.files = {designs[d].string()};
        auto elab = elaborate(fopts);
        REQUIRE(elab.ok());
        runs[d].ts = convert(*elab.design, convertOptionsFor(designs[d]));
    }

    // Spacer may time out on some properties; that weakens a verdict but never makes it wrong.
    auto solve = [](DesignRun& run) {
        run.spacer = check(run.ts, {.depth = 4,
                                    .engine = Engine::Spacer,
                                    .checkVacuity = false,
                                    .timeoutMs = 1000});
        run.kind = check(run.ts, {.depth = 6,
                                  .engine = Engine::KInduction,
                                  .checkVacuity = false,
                                  .timeoutMs = 5000});
        for (const auto& r : run.spacer.results) {
            const bool closed = r.status == CheckStatus::Proven ||
                                r.detail.find("at any depth") != std::string::npos;
            if (closed) {
                run.deep[r.name] = check(run.ts, {.depth = 16,
                                                  .property = r.name,
                                                  .checkVacuity = false,
                                                  .timeoutMs = 5000});
            }
        }
    };
    {
        std::atomic<size_t> nextRun{0};
        std::vector<std::jthread> pool;
        const unsigned workers = std::clamp(std::thread::hardware_concurrency(), 1u, 6u);
        for (unsigned w = 0; w < workers; ++w) {
            pool.emplace_back([&] {
                for (size_t d = nextRun++; d < runs.size(); d = nextRun++) {
                    try {
                        solve(runs[d]);
                    } catch (...) {
                        runs[d].error = std::current_exception();
                    }
                }
            });
        }
    }

    size_t proven = 0, deepTraces = 0, traces = 0, incomplete = 0;
    for (size_t d = 0; d < designs.size(); ++d) {
        if (runs[d].error)
            std::rethrow_exception(runs[d].error);
        const DesignRun& run = runs[d];
        TraceValidator validator(run.ts);
        REQUIRE(run.spacer.results.size() == run.kind.results.size());
        for (size_t i = 0; i < run.spacer.results.size(); ++i) {
            const auto& r = run.spacer.results[i];
            const auto& k = run.kind.results[i];
            INFO("Property: " << designs[d].filename().string() << "::" << r.name << " " << r.detail);
            if (auto it = run.deep.find(r.name); it != run.deep.end()) {
                REQUIRE(it->second.results.size() == 1);
                CHECK(it->second.results[0].status != CheckStatus::Fail);
                CHECK(it->second.results[0].status != CheckStatus::Covered);
                CHECK(k.status != CheckStatus::Fail);
                CHECK(k.status != CheckStatus::Covered);
                ++proven;
            }
            if (r.status == CheckStatus::Fail || r.status == CheckStatus::Covered) {
                CHECK(k.status != CheckStatus::Proven);
                const Property* prop = findPropertyByName(run.ts, r.name);
                REQUIRE(prop != nullptr);
                REQUIRE(r.cex.has_value());
                const auto kind = r.isCover() ? TraceValidator::TraceKind::CoverHit
                                              : TraceValidator::TraceKind::AssertFail;
                if (r.cex->hasUnknownSignals) {
                    // Filling in signals outside the cone of influence ran out of time, which
                    // must be announced. Replay a complete trace of the same property instead.
                    CHECK_FALSE(r.cex->warning.empty());
                    const auto full = check(run.ts, {.depth = r.cex->failCycle + 1,
                                                     .property = r.name,
                                                     .enableCoi = false,
                                                     .checkVacuity = false});
                    REQUIRE(full.results.size() == 1);
                    CHECK(full.results[0].status == r.status);
                    REQUIRE(full.results[0].cex.has_value());
                    CHECK(validator.validate(*full.results[0].cex, *prop, kind) == "");
                    ++incomplete;
                } else {
                    CHECK(validator.validate(*r.cex, *prop, kind) == "");
                }
                ++traces;
                if (r.cex->failCycle >= 4)
                    ++deepTraces;
            }
        }
    }
    CHECK(proven >= 60);
    CHECK(traces >= 60);
    CHECK(deepTraces >= 3);
    std::cout << "[SPACER AUDIT SUMMARY] proven=" << proven << " traces=" << traces
              << " incomplete=" << incomplete << " beyond_bmc_depth=" << deepTraces << "\n";
}

TEST_CASE("Verification audit: global assumption consistency and vacuity sweep across all designs",
          "[audit][vacuity]") {
    auto designs = collectAllDesigns();
    REQUIRE(designs.size() >= 40);

    // Only intentional negative-test designs may have inconsistent assumptions or vacuous asserts.
    const std::set<std::string> expectedUnsatAssumes = {
        "contradictory_assumes.sv",
        "delayed_assume_conflict.sv",
    };
    const std::set<std::string> expectedVacuousProps = {
        "contradictory_assumes.sv::p_bogus_claim",
        "delayed_assume_conflict.sv::p_never_reaches_5",
        "immediate_cover_and_vacuity.sv::p_blocked_mode3",
        "prover_parallel_simplepath_stress.sv::p_vacuous_dead",
        "uvlo_cover_vacuity.sv::p_vacuous_negative_vdd",
    };

    size_t totalVacuityWitnessesValidated = 0;

    for (const auto& svPath : designs) {
        const std::string tag = svPath.filename().string();
        INFO("Design: " << tag);

        FrontendOptions fopts;
        fopts.files = {svPath.string()};
        auto elab = elaborate(fopts);
        REQUIRE(elab.ok());

        TransitionSystem ts = convert(*elab.design, convertOptionsFor(svPath));
        TraceValidator validator(ts);

        // Depth 18 reaches 4-bit counter wrap (cycle 16) and DAC ramp > 1 V (cycle 10).
        VacuityReport vrep =
            VacuityChecker(ts).check({.depth = 18, .enableCoi = true});

        if (expectedUnsatAssumes.contains(tag)) {
            CHECK_FALSE(vrep.assumptionsConsistent);
        } else {
            INFO("Unexpected UNSAT assumptions in " << tag << " at cycle "
                                                    << vrep.assumeConflictCycle.value_or(0));
            CHECK(vrep.assumptionsConsistent);
        }

        for (const auto& pv : vrep.properties) {
            std::string key = tag + "::" + pv.name;
            if (pv.triggered) {
                REQUIRE(pv.witness.has_value());
                const Property* prop = findPropertyByName(ts, pv.name);
                REQUIRE(prop != nullptr);
                std::string err = validator.validate(*pv.witness, *prop,
                                                     TraceValidator::TraceKind::TriggerWitness);
                INFO("Vacuity witness error for " << key << ": " << err);
                CHECK(err.empty());
                ++totalVacuityWitnessesValidated;
            } else {
                INFO("Vacuous assertion found: " << key);
                CHECK(expectedVacuousProps.contains(key));
            }
        }
    }

    CHECK(totalVacuityWitnessesValidated >= 50);
    std::cout << "[VACUITY AUDIT SUMMARY] trigger_witnesses_replayed="
              << totalVacuityWitnessesValidated << '\n';
}

namespace {

struct AuditTempSv {
    std::filesystem::path path;

    explicit AuditTempSv(const std::string& sv) {
        static const uint64_t tok = []() {
            std::random_device rd;
            return (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
        }();
        static std::atomic<uint64_t> seq{0};
        auto dir = std::filesystem::temp_directory_path() / "formalrnm_audit_fuzz";
        std::filesystem::create_directories(dir);
        path = dir / ("fuzz_" + std::to_string(tok) + "_" + std::to_string(++seq) + ".sv");
        std::ofstream os(path);
        REQUIRE(os.good());
        os << sv;
    }

    ~AuditTempSv() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

TransitionSystem compileInlineAudit(const std::string& sv) {
    AuditTempSv tmp(sv);
    FrontendOptions fopts;
    fopts.files = {tmp.path.string()};
    auto elab = elaborate(fopts);
    INFO("Diagnostics:\n" << elab.diagnostics << "\nSV:\n" << sv);
    REQUIRE(elab.ok());
    return convert(*elab.design);
}

} // namespace

TEST_CASE("Verification audit: differential oracle testing of domain bridges, BV ops, functions, and SVA temporal operators",
          "[audit][oracle]") {
    // --- 1. Exact IEEE 1800 $rtoi (truncate) & implicit real->int (round half away from 0) ---
    {
        struct Case {
            const char* realLit;
            int32_t expectedTrunc;
            int32_t expectedRound;
        };
        const std::vector<Case> cases = {
            {"0.0", 0, 0},     {"0.49", 0, 0},    {"0.5", 0, 1},      {"0.99", 0, 1},
            {"-0.01", 0, 0},   {"-0.49", 0, 0},   {"-0.5", 0, -1},    {"-0.99", 0, -1},
            {"2.5", 2, 3},     {"-2.5", -2, -3},  {"-3.75", -3, -4},  {"7.25", 7, 7},
            {"-12.5", -12, -13}, {"15.5", 15, 16},
        };

        auto fmtS8 = [](int32_t v) -> std::string {
            if (v < 0)
                return "-8'sd" + std::to_string(-v);
            return "8'sd" + std::to_string(v);
        };

        std::ostringstream sv;
        sv << "module bridge_oracle (input logic clk);\n";
        for (size_t i = 0; i < cases.size(); ++i) {
            sv << "  real r" << i << ";\n"
               << "  logic signed [7:0] tr" << i << ", rd" << i << ";\n"
               << "  assign r" << i << " = " << cases[i].realLit << ";\n"
               << "  assign tr" << i << " = $rtoi(r" << i << ");\n"
               << "  assign rd" << i << " = r" << i << ";\n"
               << "  p_tr_" << i << ": assert property (@(posedge clk) tr" << i
               << " == " << fmtS8(cases[i].expectedTrunc) << ");\n"
               << "  p_rd_" << i << ": assert property (@(posedge clk) rd" << i
               << " == " << fmtS8(cases[i].expectedRound) << ");\n";
        }
        // Negative canary: -2.5 truncates to -2, NOT -3.
        sv << "  p_canary_fail: assert property (@(posedge clk) tr9 == -8'sd3);\n"
           << "endmodule\n";

        auto ts = compileInlineAudit(sv.str());
        TraceValidator validator(ts);
        auto rep = check(ts, {.depth = 2, .engine = Engine::KInduction, .checkVacuity = false});
        for (const auto& r : rep.results) {
            INFO("Bridge oracle prop: " << r.name);
            if (r.name == "p_canary_fail") {
                CHECK(r.status == CheckStatus::Fail);
                REQUIRE(r.cex.has_value());
                CHECK(r.cex->failCycle == 0);
                CHECK(validator.validate(*r.cex, *findPropertyByName(ts, r.name),
                                         TraceValidator::TraceKind::AssertFail)
                          .empty());
            } else {
                CHECK(r.status == CheckStatus::Proven);
            }
        }
    }

    // --- 2. Randomized signed/unsigned BV ops, shifts, and early-return function oracle ---
    {
        std::mt19937 rng(0xF024A1u);
        std::uniform_int_distribution<int> s8Dist(-128, 127);
        std::uniform_int_distribution<int> shDist(0, 7);

        std::ostringstream sv;
        sv << "module bv_and_fn_oracle (input logic clk);\n"
           << "  function automatic int first_neg_idx(input real a [0:3]);\n"
           << "    for (int i = 0; i < 4; i++) begin\n"
           << "      if (a[i] < 0.0) return i;\n"
           << "    end\n"
           << "    return -1;\n"
           << "  endfunction\n";

        for (int tc = 0; tc < 12; ++tc) {
            int8_t a = static_cast<int8_t>(s8Dist(rng));
            int8_t b = static_cast<int8_t>(s8Dist(rng));
            int sh = shDist(rng);

            int8_t sum = static_cast<int8_t>(static_cast<uint8_t>(a) + static_cast<uint8_t>(b));
            int8_t diff = static_cast<int8_t>(static_cast<uint8_t>(a) - static_cast<uint8_t>(b));
            int8_t ashr = static_cast<int8_t>(a >> sh);
            uint8_t lshr = static_cast<uint8_t>(static_cast<uint8_t>(a) >> sh);
            bool slt = (a < b);
            bool ult = (static_cast<uint8_t>(a) < static_cast<uint8_t>(b));

            sv << "  logic signed [7:0] sa" << tc << ", sb" << tc << ", ssum" << tc << ", sdiff"
               << tc << ", sashr" << tc << ";\n"
               << "  logic [7:0] ua" << tc << ", ub" << tc << ", ulshr" << tc << ";\n"
               << "  assign sa" << tc << " = " << static_cast<int>(a) << ";\n"
               << "  assign sb" << tc << " = " << static_cast<int>(b) << ";\n"
               << "  assign ua" << tc << " = 8'd" << static_cast<int>(static_cast<uint8_t>(a))
               << ";\n"
               << "  assign ub" << tc << " = 8'd" << static_cast<int>(static_cast<uint8_t>(b))
               << ";\n"
               << "  assign ssum" << tc << " = sa" << tc << " + sb" << tc << ";\n"
               << "  assign sdiff" << tc << " = sa" << tc << " - sb" << tc << ";\n"
               << "  assign sashr" << tc << " = sa" << tc << " >>> " << sh << ";\n"
               << "  assign ulshr" << tc << " = ua" << tc << " >> " << sh << ";\n"
               << "  p_bv_" << tc << ": assert property (@(posedge clk) "
               << "(ssum" << tc << " == " << static_cast<int>(sum) << ") && "
               << "(sdiff" << tc << " == " << static_cast<int>(diff) << ") && "
               << "(sashr" << tc << " == " << static_cast<int>(ashr) << ") && "
               << "(ulshr" << tc << " == 8'd" << static_cast<int>(lshr) << ") && "
               << "((sa" << tc << " < sb" << tc << ") == 1'b" << (slt ? 1 : 0) << ") && "
               << "((ua" << tc << " < ub" << tc << ") == 1'b" << (ult ? 1 : 0) << "));\n";

            // Also test random 4-element real array through `first_neg_idx`.
            int expectedIdx = -1;
            sv << "  real arr" << tc << " [0:3];\n";
            for (int k = 0; k < 4; ++k) {
                int v = (static_cast<int>(rng() % 7) - 2); // -2..+4
                if (v < 0 && expectedIdx == -1)
                    expectedIdx = k;
                sv << "  assign arr" << tc << "[" << k << "] = " << v << ".0;\n";
            }
            sv << "  int idx" << tc << ";\n"
               << "  assign idx" << tc << " = first_neg_idx(arr" << tc << ");\n"
               << "  p_fn_" << tc << ": assert property (@(posedge clk) idx" << tc
               << " == " << expectedIdx << ");\n";
        }
        sv << "endmodule\n";

        auto ts = compileInlineAudit(sv.str());
        auto rep = check(ts, {.depth = 2, .engine = Engine::KInduction, .checkVacuity = false});
        for (const auto& r : rep.results) {
            INFO("BV/Fn oracle prop: " << r.name);
            CHECK(r.status == CheckStatus::Proven);
        }
    }

    // --- 3. Randomized waveform differential oracle for SVA temporal operators ---
    // Compares FormalRNM's synthesized SVA monitors (`##N`, `##[m:n]`, `|=>`,
    // `$rose`, `$fell`, standalone `a ##1 b`) against a textbook C++ temporal oracle
    // on 10 random 8-cycle waveforms (verifying status AND exact failCycle!).
    {
        std::mt19937 rng(0x57A123u);
        constexpr int kCycles = 8;

        for (int trial = 0; trial < 10; ++trial) {
            std::vector<bool> a(kCycles), b(kCycles);
            for (int t = 0; t < kCycles; ++t) {
                a[t] = (rng() % 3) == 0; // ~33% high
                b[t] = (rng() % 2) == 0; // ~50% high
            }

            // Compute textbook exact first failure cycle for each SVA property over [0..kCycles-1]:
            //   1. `a |-> ##2 b`: fails at first t >= 2 where a[t-2] && !b[t].
            std::optional<uint32_t> expFixed2;
            for (int t = 2; t < kCycles; ++t) {
                if (a[t - 2] && !b[t]) {
                    expFixed2 = static_cast<uint32_t>(t);
                    break;
                }
            }
            //   2. `a |-> ##[1:2] b`: fails at first t >= 2 where a[t-2] && !b[t-1] && !b[t].
            std::optional<uint32_t> expWin12;
            for (int t = 2; t < kCycles; ++t) {
                if (a[t - 2] && !b[t - 1] && !b[t]) {
                    expWin12 = static_cast<uint32_t>(t);
                    break;
                }
            }
            //   3. `$rose(a) |=> b`: fails at first t >= 2 where (!a[t-2] && a[t-1]) && !b[t].
            std::optional<uint32_t> expRoseNext;
            for (int t = 2; t < kCycles; ++t) {
                if (!a[t - 2] && a[t - 1] && !b[t]) {
                    expRoseNext = static_cast<uint32_t>(t);
                    break;
                }
            }
            //   4. Standalone `assert property (##2 b)`: fails at first t >= 2 where !b[t].
            std::optional<uint32_t> expStandaloneDelay2;
            for (int t = 2; t < kCycles; ++t) {
                if (!b[t]) {
                    expStandaloneDelay2 = static_cast<uint32_t>(t);
                    break;
                }
            }
            //   5. Cover `cover property (a ##[1:2] b)`: first t where (t>=1 && a[t-1] && b[t]) ||
            //      (t>=2 && a[t-2] && b[t]).
            std::optional<uint32_t> expCoverWin12;
            for (int t = 1; t < kCycles; ++t) {
                bool match = (a[t - 1] && b[t]) || (t >= 2 && a[t - 2] && b[t]);
                if (match) {
                    expCoverWin12 = static_cast<uint32_t>(t);
                    break;
                }
            }

            std::ostringstream sv;
            sv << "module sva_wave_oracle (input logic clk);\n"
               << "  logic [3:0] cyc;\n"
               << "  initial cyc = 4'd0;\n"
               << "  always_ff @(posedge clk) cyc <= cyc + 4'd1;\n"
               << "  logic a, b;\n"
               << "  always_comb begin\n"
               << "    a = 1'b0; b = 1'b0;\n"
               << "    case (cyc)\n";
            for (int t = 0; t < kCycles; ++t) {
                sv << "      4'd" << t << ": begin a = 1'b" << (a[t] ? 1 : 0) << "; b = 1'b"
                   << (b[t] ? 1 : 0) << "; end\n";
            }
            sv << "      default: begin a = 1'b0; b = 1'b0; end\n"
               << "    endcase\n"
               << "  end\n"
               << "  p_fixed2:    assert property (@(posedge clk) a |-> ##2 b);\n"
               << "  p_win12:     assert property (@(posedge clk) a |-> ##[1:2] b);\n"
               << "  p_rose_next: assert property (@(posedge clk) $rose(a) |=> b);\n"
               << "  p_delay2:    assert property (@(posedge clk) ##2 b);\n"
               << "  c_win12:     cover  property (@(posedge clk) a ##[1:2] b);\n"
               << "endmodule\n";

            auto ts = compileInlineAudit(sv.str());
            TraceValidator validator(ts);
            auto rep = check(ts, {.depth = kCycles, .engine = Engine::Bmc, .checkVacuity = false});
            auto repNoCoi = check(ts, {.depth = kCycles,
                                       .engine = Engine::Bmc,
                                       .enableCoi = false,
                                       .checkVacuity = false});

            auto checkAssert = [&](const std::string& name, std::optional<uint32_t> expectedFail) {
                INFO("Trial " << trial << " prop " << name);
                const PropertyResult* rOn = nullptr;
                const PropertyResult* rOff = nullptr;
                for (const auto& r : rep.results)
                    if (r.name == name)
                        rOn = &r;
                for (const auto& r : repNoCoi.results)
                    if (r.name == name)
                        rOff = &r;
                REQUIRE(rOn != nullptr);
                REQUIRE(rOff != nullptr);
                CHECK(rOn->status == rOff->status);
                if (expectedFail) {
                    CHECK(rOn->status == CheckStatus::Fail);
                    REQUIRE(rOn->cex.has_value());
                    CHECK(rOn->cex->failCycle == *expectedFail);
                    CHECK(validator.validate(*rOn->cex, *findPropertyByName(ts, name),
                                             TraceValidator::TraceKind::AssertFail)
                              .empty());
                } else {
                    CHECK(rOn->status == CheckStatus::Pass);
                }
            };

            checkAssert("p_fixed2", expFixed2);
            checkAssert("p_win12", expWin12);
            checkAssert("p_rose_next", expRoseNext);
            checkAssert("p_delay2", expStandaloneDelay2);

            // Check cover property match & exact earliest witness cycle.
            const PropertyResult* cRes = nullptr;
            for (const auto& r : rep.results)
                if (r.name == "c_win12")
                    cRes = &r;
            REQUIRE(cRes != nullptr);
            INFO("Trial " << trial << " cover c_win12");
            if (expCoverWin12) {
                CHECK(cRes->status == CheckStatus::Covered);
                REQUIRE(cRes->cex.has_value());
                CHECK(cRes->cex->failCycle == *expCoverWin12);
                CHECK(validator.validate(*cRes->cex, *findPropertyByName(ts, "c_win12"),
                                         TraceValidator::TraceKind::CoverHit)
                          .empty());
            } else {
                CHECK(cRes->status == CheckStatus::Unreachable);
            }
        }
    }

    // --- 3b. The same for `disable iff`, with a random disable waveform `r` ---
    // An attempt is discarded if `r` is high in any cycle from its start to its end, whereas
    // `$rose` and `$past` keep sampling while `r` is high (IEEE 1800 §16.9.3, §16.12).
    {
        std::mt19937 rng(0xD15AB1Eu);
        constexpr int kCycles = 8;
        size_t failuresUsingDisabledHistory = 0;

        for (int trial = 0; trial < 20; ++trial) {
            std::vector<bool> a(kCycles), b(kCycles), r(kCycles);
            for (int t = 0; t < kCycles; ++t) {
                a[t] = (rng() % 2) == 0;
                b[t] = (rng() % 2) == 0;
                r[t] = (rng() % 5) < 2;
            }
            auto rose = [&](int t) { return !a[t - 1] && a[t]; };
            auto firstFail = [&](int from, auto&& fails) {
                std::optional<uint32_t> out;
                for (int t = from; t < kCycles && !out; ++t) {
                    if (fails(t))
                        out = static_cast<uint32_t>(t);
                }
                return out;
            };
            const std::vector<std::tuple<std::string, std::string, std::optional<uint32_t>>> props =
                {
                    {"d_rose", "$rose(a) |-> b",
                     firstFail(1, [&](int t) { return !r[t] && rose(t) && !b[t]; })},
                    {"d_past2", "a == $past(a, 2)",
                     firstFail(2, [&](int t) { return !r[t] && a[t] != a[t - 2]; })},
                    {"d_next", "a |=> b",
                     firstFail(1, [&](int t) { return !r[t - 1] && !r[t] && a[t - 1] && !b[t]; })},
                    {"d_rose_next", "$rose(a) |=> b",
                     firstFail(2, [&](int t) { return !r[t - 1] && !r[t] && rose(t - 1) && !b[t]; })},
                    {"d_fixed2", "a |-> ##2 b", firstFail(2, [&](int t) {
                         return !r[t - 2] && !r[t - 1] && !r[t] && a[t - 2] && !b[t];
                     })},
                    {"d_win12", "a |-> ##[1:2] b", firstFail(2, [&](int t) {
                         return !r[t - 2] && !r[t - 1] && !r[t] && a[t - 2] && !b[t - 1] && !b[t];
                     })},
                };

            std::ostringstream sv;
            sv << "module sva_disable_oracle (input logic clk);\n"
               << "  logic [3:0] cyc;\n"
               << "  initial cyc = 4'd0;\n"
               << "  always_ff @(posedge clk) cyc <= cyc + 4'd1;\n"
               << "  logic a, b, r;\n"
               << "  always_comb begin\n"
               << "    case (cyc)\n";
            for (int t = 0; t < kCycles; ++t)
                sv << "      4'd" << t << ": begin a = " << a[t] << "; b = " << b[t]
                   << "; r = " << r[t] << "; end\n";
            sv << "      default: begin a = 0; b = 0; r = 1; end\n"
               << "    endcase\n"
               << "  end\n";
            for (const auto& [name, text, expected] : props) {
                sv << "  " << name << ": assert property (@(posedge clk) disable iff (r) " << text
                   << ");\n";
            }
            sv << "endmodule\n";
            INFO(sv.str());

            auto ts = compileInlineAudit(sv.str());
            TraceValidator validator(ts);
            for (bool coi : {true, false}) {
                auto rep = check(ts, {.depth = kCycles, .enableCoi = coi, .checkVacuity = false});
                REQUIRE(rep.results.size() == props.size());
                for (size_t i = 0; i < props.size(); ++i) {
                    const auto& [name, text, expected] = props[i];
                    const auto& res = rep.results[i];
                    INFO("Trial " << trial << " prop " << name << " coi " << coi);
                    REQUIRE(res.name == name);
                    CHECK(res.status == (expected ? CheckStatus::Fail : CheckStatus::Pass));
                    if (!expected || !res.cex)
                        continue;
                    CHECK(res.cex->failCycle == *expected);
                    CHECK(validator.validate(*res.cex, *findPropertyByName(ts, name),
                                             TraceValidator::TraceKind::AssertFail)
                              .empty());
                    if (name == "d_rose" && r[*expected - 1])
                        ++failuresUsingDisabledHistory;
                }
            }
        }
        // The reset-exit case must really occur in the random waveforms.
        CHECK(failuresUsingDisabledHistory >= 2);
    }

    // --- 4. Targeted coverage of previously unexercised operators & aggregate paths ---
    // Covers: scientific-notation real constants (`1.5e-6`, `-2.5e-5`, `2e6`), real `/`,
    // BV `/`, `%`, `^`, `~^`, `'1`/`'0`, LHS indexed part-select `[i*4 +: 4]`,
    // aggregate ternary (`sel ? net_a : net_b`), and direct member access on function call.
    {
        const std::string sv = R"(
            module extra_ops_oracle (
                input  logic       clk,
                input  logic       sel,
                input  logic [7:0] a,
                input  logic [7:0] b,
                input  real        vin
            );
              typedef struct {
                real V;
                real I;
              } ee_net_t;

              function automatic ee_net_t mk_net(input real v, input real i);
                return '{V: v, I: i};
              endfunction

              real micro_v, neg_micro, mega_v, scaled;
              assign micro_v   = 1.5e-6;
              assign neg_micro = -2.5e-5;
              assign mega_v    = 2.0e+6;
              assign scaled    = vin / 4.0;

              ee_net_t n0, n1, n_mux;
              assign n0 = mk_net(1.8, 0.01);
              assign n1 = mk_net(3.3, 0.02);
              assign n_mux = sel ? n0 : n1;

              real fn_v;
              assign fn_v = mk_net(2.5, 0.1).V;

              logic [7:0] all_ones, all_zeros, x_xor, x_xnor, q_div, r_mod, sliced;
              assign all_ones  = '1;
              assign all_zeros = '0;
              assign x_xor     = a ^ b;
              assign x_xnor    = a ~^ b;
              assign q_div     = 8'd23 / 8'd5;
              assign r_mod     = 8'd23 % 8'd5;

              always_comb begin
                sliced = 8'd0;
                for (int i = 0; i < 2; i++) begin
                  sliced[i*4 +: 4] = a[i*4 +: 4];
                end
              end

              always_comb begin
                a_vin: assume (vin >= 0.0 && vin <= 4.0);
              end

              p_sci:       assert property (@(posedge clk) (micro_v * mega_v == 3.0) && (neg_micro * mega_v == -50.0));
              p_real_div:  assert property (@(posedge clk) scaled >= 0.0 && scaled <= 1.0);
              p_agg_mux:   assert property (@(posedge clk) sel ? (n_mux.V == 1.8 && n_mux.I == 0.01)
                                                               : (n_mux.V == 3.3 && n_mux.I == 0.02));
              p_fn_member: assert property (@(posedge clk) fn_v == 2.5);
              p_unbased:   assert property (@(posedge clk) (all_ones == 8'hFF) && (all_zeros == 8'h00));
              p_xor_xnor:  assert property (@(posedge clk) x_xnor == ~x_xor);
              p_div_mod:   assert property (@(posedge clk) (q_div == 8'd4) && (r_mod == 8'd3));
              p_sliced:    assert property (@(posedge clk) sliced == a);
            endmodule
        )";

        auto ts = compileInlineAudit(sv);
        auto rep = check(ts, {.depth = 2, .engine = Engine::KInduction, .checkVacuity = false});
        for (const auto& r : rep.results) {
            INFO("Extra ops oracle prop: " << r.name);
            CHECK(r.status == CheckStatus::Proven);
        }
    }
}

TEST_CASE("Verification audit: differential expression encoder test against slang EvalContext",
          "[audit][oracle][differential]") {
    std::mt19937_64 rng(0xD1FF2026ULL);

    const std::vector<uint32_t> widths = {1, 4, 7, 8, 12, 16, 32};
    const std::vector<uint32_t> shiftAmounts = {
        0, 1, 2, 3, 7, 8, 9, 15, 16, 31, 32, 255, 256, 257, 0xFFFFu, 0xFFFFFFFFu,
    };

    auto fmtLit = [](uint64_t val, uint32_t w, bool isSigned) -> std::string {
        uint64_t mask = (w >= 64) ? ~uint64_t{0} : ((uint64_t{1} << w) - 1);
        uint64_t v = val & mask;
        std::ostringstream os;
        os << w << (isSigned ? "'sh" : "'h") << std::hex << v;
        return os.str();
    };

    struct ExprSpec {
        std::string name;
        uint32_t outW = 8;
        bool outSigned = false;
    };

    std::ostringstream sv;
    sv << "module slang_diff_oracle (\n"
       << "  input logic clk";

    // Pre-declare symbolic inputs for each trial so we test BOTH constant AST nodes AND
    // symbolic Z3 expressions constrained via assume.
    constexpr int kNumTrials = 64;
    struct TrialData {
        uint32_t w = 8;
        bool isSigned = false;
        uint64_t a = 0;
        uint64_t b = 0;
        uint32_t sh = 0;
        int opKind = 0;
    };
    std::vector<TrialData> trials;
    trials.reserve(kNumTrials);

    for (int t = 0; t < kNumTrials; ++t) {
        TrialData td;
        td.w = widths[rng() % widths.size()];
        td.isSigned = (rng() % 2) != 0;
        uint64_t mask = (td.w >= 64) ? ~uint64_t{0} : ((uint64_t{1} << td.w) - 1);
        // Bias toward corner cases (0, 1, MSB-only, all-ones) as well as uniform random values.
        auto pickVal = [&]() -> uint64_t {
            switch (rng() % 8) {
                case 0: return 0;
                case 1: return 1;
                case 2: return uint64_t{1} << (td.w - 1); // MSB set (INT_MIN if signed!)
                case 3: return mask;                       // all 1s (-1 if signed!)
                default: return rng() & mask;
            }
        };
        td.a = pickVal();
        td.b = pickVal();
        td.sh = shiftAmounts[rng() % shiftAmounts.size()];
        td.opKind = t % 21; // guarantee every operator family is exercised multiple times!
        // Keep divisor nonzero for div/mod differential tests (div-by-zero tested separately).
        if ((td.opKind == 3 || td.opKind == 4) && td.b == 0)
            td.b = 1;
        trials.push_back(td);

        std::string sgn = td.isSigned ? "signed " : "";
        sv << ",\n  input logic " << sgn << "[" << (td.w - 1) << ":0] a" << t
           << ",\n  input logic " << sgn << "[" << (td.w - 1) << ":0] b" << t
           << ",\n  input logic [31:0] sh" << t;
    }
    sv << "\n);\n";

    // Explicit edge-case canaries that specifically catch Review #3 and #4.
    sv << "  logic [7:0] c_u8_ashr, d_u8_ashr;\n"
       << "  logic signed [7:0] c_s8_ashr, d_s8_ashr;\n"
       << "  logic [7:0] c_wide_lshr, d_wide_lshr, c_wide_shl, d_wide_shl, c_neg_sh, d_neg_sh;\n"
       << "  assign c_u8_ashr   = 8'h80 >>> 1;\n"
       << "  assign c_s8_ashr   = 8'sh80 >>> 1;\n"
       << "  assign c_wide_lshr = 8'hFF >> 32'd256;\n"
       << "  assign c_wide_shl  = 8'hFF << 32'd256;\n"
       << "  assign c_neg_sh    = 8'hFF >> -32'sd1;\n";

    std::vector<ExprSpec> specs;
    specs.push_back({"c_u8_ashr", 8, false});
    specs.push_back({"c_s8_ashr", 8, true});
    specs.push_back({"c_wide_lshr", 8, false});
    specs.push_back({"c_wide_shl", 8, false});
    specs.push_back({"c_neg_sh", 8, false});

    std::vector<std::pair<std::string, std::string>> constToDyn;

    for (int t = 0; t < kNumTrials; ++t) {
        const auto& td = trials[t];
        std::string la = fmtLit(td.a, td.w, td.isSigned);
        std::string lb = fmtLit(td.b, td.w, td.isSigned);
        std::string lsh = fmtLit(td.sh, 32, false);
        std::string va = "a" + std::to_string(t);
        std::string vb = "b" + std::to_string(t);
        std::string vsh = "sh" + std::to_string(t);

        uint32_t outW = td.w;
        bool outSigned = td.isSigned;
        auto mkExprText = [&](const std::string& x, const std::string& y,
                              const std::string& sh) -> std::string {
            switch (td.opKind) {
                case 0: return "(" + x + " + " + y + ")";
                case 1: return "(" + x + " - " + y + ")";
                case 2: return "(" + x + " * " + y + ")";
                case 3: return "(" + x + " / " + y + ")";
                case 4: return "(" + x + " % " + y + ")";
                case 5: return "(" + x + " & " + y + ")";
                case 6: return "(" + x + " | " + y + ")";
                case 7: return "(" + x + " ^ " + y + ")";
                case 8: return "(" + x + " ~^ " + y + ")";
                case 9: return "(" + x + " << " + sh + ")";
                case 10: return "(" + x + " >> " + sh + ")";
                case 11: return "(" + x + " >>> " + sh + ")"; // exercises BOTH signed & unsigned!
                case 12: return "(~" + x + ")";
                case 13: return "(-" + x + ")";
                case 14: outW = 1; outSigned = false; return "(" + x + " < " + y + ")";
                case 15: outW = 1; outSigned = false; return "(" + x + " <= " + y + ")";
                case 16: outW = 1; outSigned = false; return "(" + x + " == " + y + ")";
                case 17: outW = 1; outSigned = false; return "(&" + x + ")";
                case 18: outW = 1; outSigned = false; return "(|" + x + ")";
                case 19: outW = 1; outSigned = false; return "(^" + x + ")";
                case 20:
                    outW = td.w * 2;
                    outSigned = false;
                    return "{" + x + ", " + y + "}";
                default: return x;
            }
        };

        std::string cExpr = mkExprText(la, lb, lsh);
        std::string dExpr = mkExprText(va, vb, vsh);

        std::string cName = "oc_" + std::to_string(t);
        std::string dName = "od_" + std::to_string(t);
        std::string outSgn = outSigned ? "signed " : "";
        sv << "  logic " << outSgn << "[" << (outW - 1) << ":0] " << cName << ", " << dName
           << ";\n"
           << "  assign " << cName << " = " << cExpr << ";\n"
           << "  assign " << dName << " = " << dExpr << ";\n";

        specs.push_back({cName, outW, outSigned});
        constToDyn.emplace_back(cName, dName);
    }

    sv << "  always_comb begin\n";
    for (int t = 0; t < kNumTrials; ++t) {
        const auto& td = trials[t];
        sv << "    assume (a" << t << " == " << fmtLit(td.a, td.w, td.isSigned) << ");\n"
           << "    assume (b" << t << " == " << fmtLit(td.b, td.w, td.isSigned) << ");\n"
           << "    assume (sh" << t << " == " << fmtLit(td.sh, 32, false) << ");\n";
    }
    sv << "  end\n";
    sv << "endmodule\n";

    AuditTempSv tmp(sv.str());
    FrontendOptions fopts;
    fopts.files = {tmp.path.string()};
    auto elab = elaborate(fopts);
    INFO("Diagnostics:\n" << elab.diagnostics);
    REQUIRE(elab.ok());

    // Step 1: Evaluate every constant continuous assignment RHS directly via slang's EvalContext.
    std::unordered_map<std::string, slang::SVInt> slangGroundTruth;
    slang::ast::EvalContext evalCtx(elab.design->top());
    for (const auto& member : elab.design->top().body.members()) {
        if (member.kind != slang::ast::SymbolKind::ContinuousAssign)
            continue;
        const auto& ca = member.as<slang::ast::ContinuousAssignSymbol>();
        const auto* assign = ca.getAssignment().as_if<slang::ast::AssignmentExpression>();
        if (!assign)
            continue;
        const auto* nv = assign->left().as_if<slang::ast::ValueExpressionBase>();
        if (!nv)
            continue;
        std::string name(nv->symbol.name);
        if (name.rfind("c_", 0) != 0 && name.rfind("oc_", 0) != 0)
            continue;
        auto cv = assign->right().eval(evalCtx);
        INFO("Slang eval failed for " << name);
        REQUIRE(cv);
        REQUIRE(cv.isInteger());
        REQUIRE_FALSE(cv.integer().hasUnknown());
        slangGroundTruth.emplace(std::move(name), cv.integer());
    }
    REQUIRE(slangGroundTruth.size() == specs.size());

    // Step 2: Convert the exact same elaborated AST to IR, attach assertions comparing BOTH
    // `oc_t` (const AST) and `od_t` (symbolic AST) against slang's exact ground-truth SVInt,
    // and cross-check via BOTH Z3 AND the Z3-free TraceValidator!
    TransitionSystem ts = convert(*elab.design);
    std::unordered_map<std::string, std::string> dynOf(constToDyn.begin(), constToDyn.end());

    TraceCycle emptyRow;
    emptyRow.cycle = 0;
    emptyRow.values.resize(ts.signals.size());
    TraceValidator validator(ts);

    for (const auto& sp : specs) {
        const auto& gt = slangGroundTruth.at(sp.name);
        std::vector<bool> gtBits(sp.outW, false);
        for (uint32_t i = 0; i < sp.outW; ++i)
            gtBits[i] = (gt[static_cast<int32_t>(i)].value == 1);
        ExprPtr expectedBv = mkBV(gtBits, sp.outSigned);

        auto cId = ts.find(sp.name);
        REQUIRE(cId.has_value());
        REQUIRE(ts.signals[*cId].kind == SignalKind::Wire);

        // Cross-check Z3-free TraceValidator on the constant IR expression directly.
        auto evalVal = validator.eval(ts.signals[*cId].def, emptyRow);
        INFO("TraceValidator mismatch on " << sp.name);
        REQUIRE(evalVal.has_value());
        CHECK(evalVal->bits == gtBits);

        // Assert FormalRNM Z3 encoder == slang EvalContext for const expr.
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_diff_" + sp.name,
            .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(*cId), expectedBv}),
            .enable = mkTrue(),
        });

        // Also assert symbolic (constrained-input) expr == slang EvalContext!
        if (auto it = dynOf.find(sp.name); it != dynOf.end()) {
            auto dId = ts.find(it->second);
            REQUIRE(dId.has_value());
            ts.properties.push_back({
                .kind = Property::Kind::Assert,
                .name = "p_diff_" + it->second,
                .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(*dId), expectedBv}),
                .enable = mkTrue(),
            });
        }
    }

    auto rep = check(ts, {.depth = 1, .engine = Engine::Bmc, .enableCoi = true,
                          .checkVacuity = false});
    REQUIRE(rep.results.size() == specs.size() + constToDyn.size());
    for (const auto& r : rep.results) {
        INFO("Differential mismatch for " << r.name);
        CHECK(r.status == CheckStatus::Pass);
    }
    CHECK(rep.allPassed());
}

/// Generates random nested SystemVerilog expressions over a fixed set of typed operands.
/// `prefix` selects constant (`c`) or symbolic (`d`) operands, so both variants of a trial are
/// the same text up to operand names.
class RandomExprGen {
public:
    struct Operand {
        uint32_t width;
        bool isSigned;
        uint64_t value;
    };
    static constexpr int kInts = 8;
    static constexpr int kReals = 4;

    explicit RandomExprGen(uint64_t seed) : rng_(seed) {
        const std::vector<std::pair<uint32_t, bool>> shapes = {
            {1, false}, {3, true}, {4, false}, {5, true}, {8, false}, {8, true}, {13, false}, {16, true}};
        for (auto [w, s] : shapes) {
            uint64_t mask = (uint64_t{1} << w) - 1;
            uint64_t v = pick(4) == 0 ? (uint64_t{1} << (w - 1)) : pick(5) == 0 ? mask : rng_() & mask;
            ints.push_back({w, s, v});
        }
        for (int i = 0; i < kReals; ++i)
            reals.push_back((static_cast<int>(pick(129)) - 64) / 8.0); // exact in binary
    }

    std::string intExpr(int depth) {
        if (depth == 0 || pick(8) == 0)
            return leaf();
        auto sub = [&] { return intExpr(depth - 1); };
        switch (pick(20)) {
            case 0: return "(" + sub() + " + " + sub() + ")";
            case 1: return "(" + sub() + " - " + sub() + ")";
            case 2: return "(" + sub() + " * " + sub() + ")";
            case 3: return "(" + sub() + " / (" + sub() + " | 1'b1))";
            case 4: return "(" + sub() + " % (" + sub() + " | 1'b1))";
            case 5: return "(" + sub() + (pick(2) ? " & " : " ^ ") + sub() + ")";
            case 6: return "(" + sub() + (pick(2) ? " | " : " ~^ ") + sub() + ")";
            case 7: return "(" + sub() + (pick(2) ? " << " : " <<< ") + sub() + ")";
            case 8: return "(" + sub() + (pick(2) ? " >> " : " >>> ") + sub() + ")";
            case 9: return std::string(pick(2) ? "(-" : "(~") + sub() + ")";
            case 10: case 11: {
                static const char* const kCmp[] = {" < ", " <= ", " > ", " >= ", " == ", " != "};
                return "(" + sub() + kCmp[pick(6)] + sub() + ")";
            }
            case 12: return "(" + sub() + " ? " + sub() + " : " + sub() + ")";
            case 13: return "{" + sub() + ", " + sub() + "}";
            case 14: return "{" + std::to_string(1 + pick(3)) + "{" + sub() + "}}";
            case 15: return std::string(pick(2) ? "$signed(" : "$unsigned(") + sub() + ")";
            case 16: return std::to_string(1 + pick(20)) + "'(" + sub() + ")";
            case 17: {
                static const char* const kRed[] = {"(&", "(|", "(^", "(!"};
                return kRed[pick(4)] + sub() + ")";
            }
            case 18: return "(" + realExpr(depth - 1) + (pick(2) ? " < " : " >= ") +
                            realExpr(depth - 1) + ")";
            default: return "(" + sub() + (pick(2) ? " && " : " || ") + sub() + ")";
        }
    }

    std::string realExpr(int depth) {
        if (depth <= 0 || pick(6) == 0)
            return "@r" + std::to_string(pick(kReals));
        switch (pick(6)) {
            case 0: return "(" + realExpr(depth - 1) + " + " + realExpr(depth - 1) + ")";
            case 1: return "(" + realExpr(depth - 1) + " - " + realExpr(depth - 1) + ")";
            case 2: return "(" + realExpr(depth - 1) + " * 0.5)";
            case 3: return "(" + leaf() + " ? " + realExpr(depth - 1) + " : " + realExpr(depth - 1) + ")";
            case 4: return "$itor(" + leaf() + ")";
            default: return "(-" + realExpr(depth - 1) + ")";
        }
    }

    size_t pick(size_t n) { return static_cast<size_t>(rng_() % n); }

    std::vector<Operand> ints;
    std::vector<double> reals;

private:
    std::string leaf() {
        const size_t i = pick(kInts);
        std::string name = "@i" + std::to_string(i);
        const uint32_t w = ints[i].width;
        if (w > 1 && pick(4) == 0) {
            const size_t lo = pick(w);
            const size_t hi = lo + pick(w - lo);
            return hi == lo ? name + "[" + std::to_string(lo) + "]"
                            : name + "[" + std::to_string(hi) + ":" + std::to_string(lo) + "]";
        }
        if (pick(6) == 0)
            return std::to_string(1 + pick(12)) + (pick(2) ? "'sd1" : "'d1");
        return name;
    }

    std::mt19937_64 rng_;
};

TEST_CASE("Verification audit: random nested expressions match slang EvalContext",
          "[audit][oracle][differential]") {
    // Mixed widths and signedness, context-determined sizing, casts, selects, ?:, shifts by
    // expressions and exact-in-binary reals: the rules a single-operator test cannot reach.
    const uint64_t seed = GENERATE(1u, 2u, 3u, 4u);
    INFO("seed " << seed);
    constexpr int kTrials = 60;
    RandomExprGen gen(seed);

    auto instantiate = [](std::string text, const char* prefix) {
        for (size_t p = text.find('@'); p != std::string::npos; p = text.find('@', p))
            text.replace(p, 1, prefix);
        return text;
    };

    std::ostringstream ports, consts, assumes, body;
    for (int i = 0; i < RandomExprGen::kInts; ++i) {
        const auto& op = gen.ints[i];
        const std::string ty = std::string("logic ") + (op.isSigned ? "signed " : "") + "[" +
                               std::to_string(op.width - 1) + ":0] ";
        const std::string lit = std::to_string(op.width) + (op.isSigned ? "'sd" : "'d") +
                                std::to_string(op.value);
        ports << (i ? ", " : "") << "input " << ty << "di" << i;
        consts << "  localparam " << ty << "ci" << i << " = " << lit << ";\n";
        assumes << "  always_comb assume (di" << i << " == " << lit << ");\n";
    }
    for (int i = 0; i < RandomExprGen::kReals; ++i) {
        std::ostringstream lit;
        lit << std::fixed << std::setprecision(4) << gen.reals[i];
        ports << ", input real dr" << i;
        consts << "  localparam real cr" << i << " = " << lit.str() << ";\n";
        assumes << "  always_comb assume (dr" << i << " == " << lit.str() << ");\n";
    }
    std::vector<std::string> texts;
    for (int t = 0; t < kTrials; ++t) {
        // Every fourth trial assigns a real expression, exercising implicit real -> int rounding.
        // Shallow and deep nests mixed.
        const std::string e = t % 4 == 3 ? gen.realExpr(3) : gen.intExpr(1 + static_cast<int>(gen.pick(3)));
        const std::string ty = std::string("logic ") + (gen.pick(2) ? "signed " : "") + "[" +
                               std::to_string(gen.pick(20)) + ":0] ";
        texts.push_back(e);
        for (const char* p : {"c", "d"})
            body << "  " << ty << p << "o" << t << "; assign " << p << "o" << t << " = "
                 << instantiate(e, p) << ";\n";
    }
    AuditTempSv tmp("module rand_expr (" + ports.str() + ");\n" + consts.str() + body.str() +
                    assumes.str() + "endmodule\n");
    auto elab = elaborate({.files = {tmp.path.string()}});
    if (!elab.ok())
        FAIL("Diagnostics:\n" << elab.diagnostics);

    TransitionSystem ts = convert(*elab.design);
    slang::ast::EvalContext evalCtx(elab.design->top());
    std::map<std::string, std::string> propText;

    // Concrete input row for the Z3-free evaluator.
    TraceCycle row;
    row.values.resize(ts.signals.size());
    for (int i = 0; i < RandomExprGen::kInts; ++i) {
        const auto& op = gen.ints[i];
        std::string bits;
        for (uint32_t b = op.width; b-- > 0;)
            bits += ((op.value >> b) & 1) ? '1' : '0';
        row.values[*ts.find("di" + std::to_string(i))] = TraceValue::bv(bits);
    }
    for (int i = 0; i < RandomExprGen::kReals; ++i) {
        // Operands are multiples of 1/8.
        const std::string exact = std::to_string(static_cast<int>(gen.reals[i] * 8)) + "/8";
        row.values[*ts.find("dr" + std::to_string(i))] = TraceValue::real(exact, gen.reals[i]);
    }
    TraceValidator evaluator(ts);

    for (const auto& member : elab.design->top().body.members()) {
        if (member.kind != slang::ast::SymbolKind::ContinuousAssign)
            continue;
        const auto& assign = member.as<slang::ast::ContinuousAssignSymbol>()
                                 .getAssignment()
                                 .as<slang::ast::AssignmentExpression>();
        const std::string name(assign.left().as<slang::ast::ValueExpressionBase>().symbol.name);
        if (name[0] != 'c')
            continue;
        const auto cv = assign.right().eval(evalCtx);
        const std::string idx = name.substr(2);
        INFO("trial " << idx << ": " << texts[std::stoul(idx)]);
        REQUIRE(cv.isInteger());
        if (cv.integer().hasUnknown())
            continue;
        std::vector<bool> bits(cv.integer().getBitWidth());
        for (size_t i = 0; i < bits.size(); ++i)
            bits[i] = cv.integer()[static_cast<int32_t>(i)].value == 1;
        for (const std::string& sig : {"co" + idx, "do" + idx}) {
            const auto id = ts.find(sig);
            REQUIRE(id.has_value());
            const auto concrete = evaluator.eval(ts.signals[*id].def, row);
            REQUIRE(concrete.has_value());
            CHECK(concrete->bits == bits);
            ts.properties.push_back({
                .kind = Property::Kind::Assert,
                .name = "p_" + sig,
                .cond = mkExpr(Op::Eq, Sort::boolean(),
                               {ts.ref(*id), mkBV(bits, ts.signals[*id].sort.isSigned)}),
                .enable = mkTrue(),
            });
            propText["p_" + sig] = texts[std::stoul(idx)];
        }
    }
    CHECK(propText.size() >= 2 * kTrials * 9 / 10);

    // The evaluator above checks every translation; this checks the Z3 encoding of the same IR.
    // Deep multiply/divide nests can exceed any reasonable budget, so queries are bounded by a
    // deterministic resource limit and only a small share may stay undecided.
    const auto rep =
        check(ts, {.depth = 1, .checkVacuity = false, .rlimit = 60000, .jobs = 2});
    CHECK(rep.results.size() == propText.size());
    size_t undecided = 0;
    for (const auto& r : rep.results) {
        INFO(r.name << ": " << propText.at(r.name));
        CHECK((r.status == CheckStatus::Pass || r.status == CheckStatus::Unknown));
        undecided += r.status == CheckStatus::Unknown;
    }
    CHECK(undecided * 10 <= rep.results.size());
}

TEST_CASE("Verification audit: end-to-end semantic tests for review fixes",
          "[audit][semantics]") {
    // 1. Blocking assignments in clocked blocks + reversed async reset order.
    {
        const std::string sv = R"(
            module blocking_and_rev_rst (
                input  logic       clk,
                input  logic       rst_n,
                input  logic       sel,
                input  real        vin,
                output real        vout,
                output logic [3:0] q_mix
            );
              always @(negedge rst_n or posedge clk) begin
                if (rst_n == 1'b0) begin
                  vout  = 0.5;
                  q_mix = 4'd0;
                end else begin
                  real tmp;
                  tmp  = vin + 1.0;
                  vout = tmp * 2.0;
                  if (sel)
                    q_mix = 4'd3;
                  else
                    q_mix <= 4'd5;
                end
              end

              always_comb assume (vin >= 0.0 && vin <= 1.0);

              p_vout_bounds: assert property (@(posedge clk) disable iff (!rst_n)
                  vout >= 0.5 && vout <= 4.0);
              p_vout_step: assert property (@(posedge clk) disable iff (!rst_n)
                  $past(rst_n) |-> (vout == ($past(vin) + 1.0) * 2.0));
              p_qmix_val: assert property (@(posedge clk) disable iff (!rst_n)
                  $past(rst_n) |-> (q_mix == ($past(sel) ? 4'd3 : 4'd5)));
              p_wrong_vout_fail: assert property (@(posedge clk) disable iff (!rst_n)
                  vout <= 3.0);
            endmodule
        )";

        auto ts = compileInlineAudit(sv);
        TraceValidator validator(ts);
        auto rep = check(ts, {.depth = 4, .engine = Engine::KInduction, .checkVacuity = false});
        for (const auto& r : rep.results) {
            INFO("Prop: " << r.name);
            if (r.name == "p_wrong_vout_fail") {
                CHECK(r.status == CheckStatus::Fail);
                REQUIRE(r.cex.has_value());
                CHECK(validator.validate(*r.cex, *findPropertyByName(ts, r.name),
                                         TraceValidator::TraceKind::AssertFail)
                          .empty());
            } else {
                CHECK((r.status == CheckStatus::Proven || r.status == CheckStatus::Pass));
            }
        }
    }

    // 2. Gated $past(x, n, gating) semantics verified against exact cycles + trace replay.
    {
        const std::string sv = R"(
            module gated_past_e2e (
                input  logic       clk,
                output logic [3:0] cyc,
                output logic       en,
                output logic [3:0] x
            );
              initial cyc = 4'd0;
              always_ff @(posedge clk) cyc <= cyc + 4'd1;

              // Waveform:
              //   t=0: en=1, x=1
              //   t=1: en=0, x=9  (gated off -> shift reg holds 1)
              //   t=2: en=1, x=2  (at t=2: $past(x,1,en)==1; shifts 2 in)
              //   t=3: en=0, x=8  (at t=3: $past(x,1,en)==2, $past(x,2,en)==1)
              //   t=4: en=1, x=3  (at t=4: $past(x,1,en)==2, $past(x,2,en)==1)
              always_comb begin
                case (cyc)
                  4'd0: begin en = 1'b1; x = 4'd1; end
                  4'd1: begin en = 1'b0; x = 4'd9; end
                  4'd2: begin en = 1'b1; x = 4'd2; end
                  4'd3: begin en = 1'b0; x = 4'd8; end
                  4'd4: begin en = 1'b1; x = 4'd3; end
                  default: begin en = 1'b0; x = 4'd0; end
                endcase
              end

              // At t=2, $past(x,1,en) must be 1 (from t=0), NOT 9 (from ungated t=1)!
              p_gp1_at_t2: assert property (@(posedge clk) (cyc == 4'd2) |-> ($past(x, 1, en) == 4'd1));
              // At t=3 & t=4, $past(x,2,en) must be 1 (from t=0) and $past(x,1,en) must be 2 (from t=2).
              p_gp2_at_t4: assert property (@(posedge clk) (cyc == 4'd4) |->
                  ($past(x, 1, en) == 4'd2 && $past(x, 2, en) == 4'd1));
              // Negative canary: claiming $past(x,1,en) == 9 at t=2 MUST FAIL at cycle 2!
              p_gp1_ungated_fail: assert property (@(posedge clk) (cyc == 4'd2) |->
                  ($past(x, 1, en) == 4'd9));
            endmodule
        )";

        auto ts = compileInlineAudit(sv);
        TraceValidator validator(ts);
        auto rep = check(ts, {.depth = 6, .engine = Engine::Bmc, .checkVacuity = false});
        for (const auto& r : rep.results) {
            INFO("Gated $past prop: " << r.name);
            if (r.name == "p_gp1_ungated_fail") {
                CHECK(r.status == CheckStatus::Fail);
                REQUIRE(r.cex.has_value());
                CHECK(r.cex->failCycle == 2);
                CHECK(validator.validate(*r.cex, *findPropertyByName(ts, r.name),
                                         TraceValidator::TraceKind::AssertFail)
                          .empty());
            } else {
                CHECK(r.status == CheckStatus::Pass);
            }
        }
    }

    // 3. `restrict property`, `initial` + `always @*` order independence, module var initializers,
    //    no name-based reset on `burst`, and acyclic bit-slice chain.
    {
        const std::string sv = R"(
            module misc_review_fixes (
                input  logic       clk,
                input  logic       burst,
                input  logic       a,
                input  real        vin,
                output logic       x_before,
                output logic       x_after,
                output logic [3:0] cnt_burst,
                output real        v_init_reg,
                output real        v_init_const,
                output logic [2:0] chain
            );
              restrict property (@(posedge clk) vin >= 1.0 && vin <= 2.0);

              initial x_before = 1'b0;
              always @* x_before = a;

              always @* x_after = a;
              initial x_after = 1'b0;

              always_ff @(posedge clk) begin
                if (burst) cnt_burst <= 4'd0;
                else       cnt_burst <= cnt_burst + 4'd1;
              end

              real v_reg = 1.25;
              real k_val = 2.5;
              always_ff @(posedge clk) v_reg <= v_reg + 0.25;
              assign v_init_reg   = v_reg;
              assign v_init_const = k_val;

              assign chain[0] = a;
              assign chain[1] = chain[0];
              assign chain[2] = chain[1];

              p_restrict_works:   assert property (@(posedge clk) vin >= 1.0 && vin <= 2.0);
              p_init_order_indep: assert property (@(posedge clk) x_before == a && x_after == a);
              p_var_init_const:   assert property (@(posedge clk) v_init_const == 2.5);
              p_var_init_reg:     assert property (@(posedge clk) v_init_reg >= 1.25);
              p_chain_ok:         assert property (@(posedge clk) chain[2] == a);
              // `burst` is NOT a reset, so `cnt_burst` is unconstrained at cycle 0 -> MUST FAIL!
              p_burst_not_reset_fail: assert property (@(posedge clk) cnt_burst == 4'd0);
            endmodule
        )";

        auto ts = compileInlineAudit(sv);
        CHECK(ts.warnings.size() == 2); // x_before and x_after combinational-supersedes-init warnings
        TraceValidator validator(ts);
        auto rep = check(ts, {.depth = 4, .engine = Engine::KInduction, .checkVacuity = false});
        CHECK(rep.warnings.size() >= 2);
        for (const auto& r : rep.results) {
            INFO("Misc fix prop: " << r.name);
            if (r.name == "p_burst_not_reset_fail") {
                CHECK(r.status == CheckStatus::Fail);
                REQUIRE(r.cex.has_value());
                CHECK(r.cex->failCycle == 0);
                CHECK(validator.validate(*r.cex, *findPropertyByName(ts, r.name),
                                         TraceValidator::TraceKind::AssertFail)
                          .empty());
            } else {
                CHECK(r.status == CheckStatus::Proven);
            }
        }
    }
}
