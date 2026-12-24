// SPDX-License-Identifier: MIT
//
// The IR simplifier rewrites every design before any engine sees it, so a wrong rewrite changes
// verdicts without a trace. Random terms are simplified and the solver, which does not use the
// simplifier, must prove that the result equals the original for all signal values.

#include "bmc.hpp"
#include "ir_printer.hpp"
#include "ir_simplify.hpp"
#include "transition_system.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::ir;

namespace {

class TermGen {
public:
    TermGen(TransitionSystem& ts, uint64_t seed) : ts_(ts), rng_(seed) {
        // One wide design per few seeds: beyond 64 bits constants cannot use machine integers.
        static constexpr uint32_t kWidths[][3] = {{2, 3, 5}, {1, 8, 13}, {4, 32, 33}, {7, 64, 80}};
        for (uint32_t w : kWidths[seed % 4])
            widths_.push_back(w);
        for (int i = 0; i < 6; ++i)
            add(randomSort());
        for (int i = 0; i < 3; ++i)
            add(Sort::boolean());
        for (int i = 0; i < 2; ++i)
            add(Sort::real());
    }

    ExprPtr term(const Sort& sort, int depth) {
        // Repeated subterms are what most rewrites look for.
        if (pick(4) == 0) {
            std::vector<ExprPtr> same;
            std::copy_if(pool_.begin(), pool_.end(), std::back_inserter(same),
                         [&](const ExprPtr& e) { return e->sort == sort; });
            if (!same.empty())
                return same[index(same.size())];
        }
        ExprPtr e = sort.isReal()             ? real(depth)
                    : sort == Sort::boolean() ? boolean(depth)
                                              : vector(sort, depth);
        REQUIRE(e->sort == sort);
        pool_.push_back(e);
        return e;
    }

    Sort randomSort() {
        return Sort::bv(widths_[index(widths_.size())], pick(2) == 1);
    }
    int pick(int n) { return static_cast<int>(rng_() % static_cast<unsigned>(n)); }

private:
    size_t index(size_t n) { return static_cast<size_t>(rng_() % n); }

    void add(const Sort& sort) {
        const auto id = ts_.addSignal({.name = "v" + std::to_string(ts_.signals.size()),
                                       .sort = sort,
                                       .kind = SignalKind::Input});
        pool_.push_back(ts_.ref(id));
        leaves_.push_back(ts_.ref(id));
    }

    ExprPtr leaf(const Sort& sort) {
        std::vector<ExprPtr> same;
        std::copy_if(leaves_.begin(), leaves_.end(), std::back_inserter(same),
                     [&](const ExprPtr& e) { return e->sort == sort; });
        if (!same.empty() && pick(3) != 0)
            return same[index(same.size())];
        return constant(sort);
    }

    ExprPtr constant(const Sort& sort) {
        if (sort.isReal()) {
            static const char* const kReals[] = {"0.0", "1.0",  "-1.0", "0.5",
                                                 "1/3", "-2.5", "3.0",  "1e-3"};
            return mkReal(kReals[pick(8)]);
        }
        std::vector<bool> bits(sort.width);
        const int kind = pick(5); // zero, one, all ones, only the sign bit, random
        for (size_t i = 0; i < bits.size(); ++i) {
            bits[i] = kind == 1   ? i == 0
                      : kind == 2 ? true
                      : kind == 3 ? i + 1 == bits.size()
                      : kind == 4 ? pick(2) == 1
                                  : false;
        }
        return mkBV(std::move(bits), sort.isSigned);
    }

    ExprPtr boolean(int depth) {
        static constexpr Op kCompare[] = {Op::Eq, Op::Ne, Op::Lt, Op::Le, Op::Gt, Op::Ge};
        static constexpr Op kReduce[] = {Op::RedAnd, Op::RedOr, Op::RedXor};
        const Sort b = Sort::boolean();
        switch (depth == 0 ? 0 : pick(9)) {
            case 1: return mkExpr(Op::LogNot, b, {term(b, depth - 1)});
            case 2: return mkExpr(Op::LogAnd, b, {term(b, depth - 1), term(b, depth - 1)});
            case 3: return mkExpr(Op::LogOr, b, {term(b, depth - 1), term(b, depth - 1)});
            case 4: return ite(b, depth);
            case 5: return mkExpr(kReduce[pick(3)], b, {term(randomSort(), depth - 1)});
            case 6: {
                const Sort s = pick(3) ? randomSort() : Sort::real();
                return mkExpr(kCompare[pick(6)], b, {term(s, depth - 1), term(s, depth - 1)});
            }
            case 7: {
                // A resized operand against a constant, which may not fit the narrow operand.
                const Sort s = randomSort();
                ExprPtr l = resize(s, depth), r = constant(s);
                if (pick(2))
                    std::swap(l, r);
                return mkExpr(kCompare[pick(6)], b, {l, r});
            }
            case 8: {
                const Sort s = randomSort();
                return mkExpr(kCompare[pick(6)], b, {resize(s, depth), resize(s, depth)});
            }
            default: return leaf(b);
        }
    }

    ExprPtr vector(const Sort& s, int depth) {
        static constexpr Op kBinary[] = {Op::Add, Op::Sub, Op::BitAnd, Op::BitOr, Op::BitXor};
        static constexpr Op kShift[] = {Op::Shl, Op::LShr, Op::AShr};
        if (depth == 0)
            return leaf(s);
        switch (pick(10)) {
            case 0: return mkExpr(pick(2) ? Op::BitNot : Op::Neg, s, {term(s, depth - 1)});
            case 1:
            case 2: return mkExpr(kBinary[pick(5)], s, {term(s, depth - 1), term(s, depth - 1)});
            case 3: {
                // Constant factors and divisors keep the queries easy for the solver.
                ExprPtr c = constant(s);
                if (std::none_of(c->bits().begin(), c->bits().end(), [](bool x) { return x; }))
                    c = mkBV(1, s.width, s.isSigned);
                if (s.width <= 8 && pick(3) == 0)
                    return mkExpr(pick(2) ? Op::Div : Op::Mod, s, {term(s, depth - 1), c});
                ExprPtr x = pick(3) ? term(s, depth - 1) : constant(s);
                return pick(2) ? mkExpr(Op::Mul, s, {x, c}) : mkExpr(Op::Mul, s, {c, x});
            }
            case 4: return mkExpr(kShift[pick(3)], s, {term(s, depth - 1), constant(s)});
            case 5: return resize(s, depth);
            case 6:
            case 7: return ite(s, depth);
            case 8: {
                if (s.isSigned || s.width < 2)
                    return leaf(s);
                const uint32_t low = 1 + static_cast<uint32_t>(pick(static_cast<int>(s.width) - 1));
                return mkExpr(Op::Concat, s,
                              {slice(s.width - low, depth), slice(low, depth)});
            }
            default: return s.isSigned ? leaf(s) : slice(s.width, depth);
        }
    }

    ExprPtr resize(const Sort& s, int depth) {
        return mkExpr(pick(2) ? Op::ZExt : Op::SExt, s, {term(randomSort(), depth - 1)});
    }

    /// `width` unsigned bits cut out of some term, or a constant.
    ExprPtr slice(uint32_t width, int depth) {
        const Sort from = randomSort();
        if (from.width < width || pick(4) == 0)
            return constant(Sort::bv(width));
        const uint32_t lo = static_cast<uint32_t>(pick(static_cast<int>(from.width - width) + 1));
        return mkExtract(term(from, depth - 1), lo + width - 1, lo);
    }

    ExprPtr ite(const Sort& s, int depth) {
        ExprPtr c = term(Sort::boolean(), depth - 1);
        ExprPtr t = term(s, depth - 1), f = term(s, depth - 1);
        if (depth > 1 && pick(2)) {
            // The inner conditional repeats the outer condition or a part of it.
            const ExprPtr inner = c->args.empty() || c->args[0]->sort != Sort::boolean()
                                      ? c
                                      : c->args[index(c->args.size())];
            if (inner->sort == Sort::boolean())
                t = mkExpr(Op::Ite, s, {inner, t, term(s, depth - 1)});
        }
        if (pick(3) == 0 && (s.isReal() || s.width > 1)) // conditional accumulator
            t = mkExpr(pick(2) ? Op::Add : Op::Sub, s, {f, t});
        if (pick(4) == 0)
            std::swap(t, f);
        return mkExpr(Op::Ite, s, {c, t, f});
    }

    ExprPtr real(int depth) {
        const Sort r = Sort::real();
        if (depth == 0)
            return leaf(r);
        switch (pick(7)) {
            case 0: return mkExpr(Op::Add, r, {term(r, depth - 1), term(r, depth - 1)});
            case 1: return mkExpr(Op::Sub, r, {term(r, depth - 1), term(r, depth - 1)});
            case 2: {
                const ExprPtr x = term(r, depth - 1), c = constant(r);
                return pick(2) ? mkExpr(Op::Mul, r, {x, c}) : mkExpr(Op::Mul, r, {c, x});
            }
            case 3: {
                static const char* const kDivisors[] = {"1.0", "-2.0", "0.25", "3/7"};
                return mkExpr(Op::Div, r, {term(r, depth - 1), mkReal(kDivisors[pick(4)])});
            }
            case 4: return mkExpr(Op::Neg, r, {term(r, depth - 1)});
            default: return ite(r, depth);
        }
    }

    TransitionSystem& ts_;
    std::mt19937_64 rng_;
    std::vector<uint32_t> widths_;
    std::vector<ExprPtr> pool_, leaves_;
};

} // namespace

TEST_CASE("Simplified terms equal the originals", "[simplify][oracle]") {
    constexpr int kTerms = 24;
    int changed = 0, unknown = 0;
    for (uint64_t seed = 1; seed <= 150; ++seed) {
        TransitionSystem ts;
        ts.top = "terms";
        TermGen gen(ts, seed);
        std::vector<SignalId> before;
        for (int i = 0; i < kTerms; ++i) {
            const Sort sort = i % 4 == 0   ? Sort::boolean()
                              : i % 4 == 1 ? Sort::real()
                                           : gen.randomSort();
            const ExprPtr e = gen.term(sort, 3);
            before.push_back(ts.addSignal(
                {.name = "t" + std::to_string(i), .sort = sort, .kind = SignalKind::Wire}));
            ts.signals[before.back()].def = e;
        }
        TransitionSystem simplified = ts;
        simplify(simplified);
        REQUIRE(simplified.signals.size() == ts.signals.size());

        for (int i = 0; i < kTerms; ++i) {
            const SignalId id = before[static_cast<size_t>(i)];
            const ExprPtr after = simplified.signals[id].def;
            const Sort sort = ts.signals[id].sort;
            CHECK(after->sort == sort);
            changed += ir::toString(ts, after) != ir::toString(ts, ts.signals[id].def);
            const auto equal = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(id), after});
            ts.properties.push_back(
                {.kind = Property::Kind::Assert, .name = "eq" + std::to_string(i), .cond = equal});
        }
        // The comparison itself must be able to fail.
        ts.properties.push_back({.kind = Property::Kind::Assert,
                                 .name = "canary",
                                 .cond = mkExpr(Op::Ne, Sort::boolean(),
                                                {ts.ref(before[0]),
                                                 simplified.signals[before[0]].def})});
        const auto rep = check(ts, {.depth = 1,
                                    .enableCoi = false,
                                    .checkVacuity = false,
                                    .timeoutMs = 5000,
                                    .jobs = 1});
        REQUIRE(rep.results.size() == kTerms + 1);
        CHECK(rep.results.back().status == CheckStatus::Fail);
        for (size_t i = 0; i < kTerms; ++i) {
            INFO("seed " << seed << " term " << i << "\n  before: "
                         << ir::toString(ts, ts.signals[before[i]].def)
                         << "\n  after:  " << ir::toString(ts, simplified.signals[before[i]].def));
            CHECK(std::string(formalrnm::toString(rep.results[i].status)) != "FAIL");
            unknown += rep.results[i].status == CheckStatus::Unknown;
        }
    }
    std::cout << "[SIMPLIFY ORACLE] terms=" << 150 * kTerms << " changed=" << changed
              << " unknown=" << unknown << '\n';
    CHECK(changed >= 500);
    CHECK(unknown <= 20);
}
