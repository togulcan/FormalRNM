// SPDX-License-Identifier: MIT
// Unit tests for the IR simplifier: Z3 proves that it keeps the meaning.

#include "bmc.hpp"
#include "ir.hpp"
#include "ir_simplify.hpp"
#include "prover_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::ir;

TEST_CASE("Formal SMT equivalence stress: IrSimplifier preserves bit-exact semantics on 34 adversarial cases",
          "[bmc][simplify][stress]") {
    TransitionSystem ts;
    ts.top = "simplifier_equiv_stress";

    auto idU4 = ts.addSignal({.name = "u4", .sort = Sort::bv(4, false), .kind = SignalKind::Input});
    auto idV4 = ts.addSignal({.name = "v4", .sort = Sort::bv(4, false), .kind = SignalKind::Input});
    auto idS4 = ts.addSignal({.name = "s4", .sort = Sort::bv(4, true), .kind = SignalKind::Input});
    auto idT4 = ts.addSignal({.name = "t4", .sort = Sort::bv(4, true), .kind = SignalKind::Input});
    auto idSh = ts.addSignal({.name = "sh", .sort = Sort::bv(4, false), .kind = SignalKind::Input});
    auto idC1 = ts.addSignal({.name = "c1", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idC2 = ts.addSignal({.name = "c2", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idR1 = ts.addSignal({.name = "r1", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idR2 = ts.addSignal({.name = "r2", .sort = Sort::real(), .kind = SignalKind::Input});

    auto u4 = ts.ref(idU4);
    auto v4 = ts.ref(idV4);
    auto s4 = ts.ref(idS4);
    auto t4 = ts.ref(idT4);
    auto sh = ts.ref(idSh);
    auto c1 = ts.ref(idC1);
    auto c2 = ts.ref(idC2);
    auto r1 = ts.ref(idR1);
    auto r2 = ts.ref(idR2);

    auto z32s = [](ExprPtr e) { return mkExpr(Op::ZExt, Sort::bv(32, true), {std::move(e)}); };
    auto z32u = [](ExprPtr e) { return mkExpr(Op::ZExt, Sort::bv(32, false), {std::move(e)}); };
    auto s32s = [](ExprPtr e) { return mkExpr(Op::SExt, Sort::bv(32, true), {std::move(e)}); };
    auto c32s = [](int64_t v) { return mkBV(static_cast<uint64_t>(v), 32, true); };

    std::vector<std::pair<std::string, ExprPtr>> cases = {
        {"narrow_add_zext",
         mkExpr(Op::ZExt, Sort::bv(4), {mkExpr(Op::Add, Sort::bv(32, true), {z32s(u4), c32s(1)})})},
        {"narrow_nested_mul_add",
         mkExpr(Op::ZExt, Sort::bv(4),
                {mkExpr(Op::Add, Sort::bv(32, true),
                        {z32s(u4), mkExpr(Op::Mul, Sort::bv(32, true), {z32s(v4), c32s(3)})})})},
        {"narrow_signed_sub",
         mkExpr(Op::SExt, Sort::bv(4, true),
                {mkExpr(Op::Sub, Sort::bv(32, true), {s32s(s4), s32s(t4)})})},
        {"extract_concat_sub",
         mkExtract(mkExpr(Op::Sub, Sort::bv(16),
                          {mkExpr(Op::Concat, Sort::bv(16), {mkBV(0xABCu, 12), u4}),
                           mkExpr(Op::ZExt, Sort::bv(16), {v4})}),
                   3, 0)},
        {"extract_upper_zext_zero", mkExtract(mkExpr(Op::ZExt, Sort::bv(8), {u4}), 7, 4)},
        {"extract_shl_no_shift_trunc",
         mkExtract(mkExpr(Op::Shl, Sort::bv(8),
                          {mkExpr(Op::ZExt, Sort::bv(8), {u4}),
                           mkExpr(Op::ZExt, Sort::bv(8), {sh})}),
                   3, 0)},
        {"cmp_zext_in_range_lt", mkExpr(Op::Lt, Sort::boolean(), {z32s(u4), c32s(5)})},
        {"cmp_zext_oob_pos_lt", mkExpr(Op::Lt, Sort::boolean(), {z32s(u4), c32s(20)})},
        {"cmp_zext_neg_const_lt", mkExpr(Op::Lt, Sort::boolean(), {z32s(u4), c32s(-1)})},
        {"cmp_zext_oob_eq", mkExpr(Op::Eq, Sort::boolean(), {z32s(u4), c32s(20)})},
        {"cmp_zext_oob_ne", mkExpr(Op::Ne, Sort::boolean(), {z32s(u4), c32s(20)})},
        {"cmp_sext_in_range_neg_lt", mkExpr(Op::Lt, Sort::boolean(), {s32s(s4), c32s(-3)})},
        {"cmp_sext_oob_neg_lt", mkExpr(Op::Lt, Sort::boolean(), {s32s(s4), c32s(-20)})},
        {"cmp_sext_oob_pos_ge", mkExpr(Op::Ge, Sort::boolean(), {s32s(s4), c32s(15)})},
        {"cmp_both_zext_lt", mkExpr(Op::Lt, Sort::boolean(), {z32u(u4), z32u(v4)})},
        {"cmp_both_sext_le", mkExpr(Op::Le, Sort::boolean(), {s32s(s4), s32s(t4)})},
        {"sext_over_strict_zext",
         mkExpr(Op::SExt, Sort::bv(8, true), {mkExpr(Op::ZExt, Sort::bv(6, true), {u4})})},
        {"narrow_ite_arith",
         mkExpr(Op::ZExt, Sort::bv(4),
                {mkIte(c1, mkExpr(Op::Add, Sort::bv(32, true), {z32s(u4), c32s(7)}),
                       mkExpr(Op::Sub, Sort::bv(32, true), {z32s(v4), c32s(2)}))})},
        {"bv_identities",
         mkExpr(Op::BitOr, Sort::bv(4),
                {mkExpr(Op::BitXor, Sort::bv(4), {u4, u4}),
                 mkExpr(Op::BitAnd, Sort::bv(4), {v4, mkBV(0xFu, 4)})})},
        {"real_identities",
         mkExpr(Op::Add, Sort::real(),
                {mkExpr(Op::Mul, Sort::real(), {r1, mkReal("1.0")}),
                 mkExpr(Op::Sub, Sort::real(), {r2, r2})})},
        {"ite_inverted_cond", mkIte(mkNot(c1), u4, v4)},
        {"extract_bitand_concat",
         mkExpr(Op::ZExt, Sort::bv(4),
                {mkExpr(Op::BitAnd, Sort::bv(8),
                        {mkExpr(Op::Concat, Sort::bv(8), {u4, v4}), mkBV(0x0Fu, 8)})})},
        {"real_rat_div_add_fold",
         mkExpr(Op::Add, Sort::real(),
                {mkExpr(Op::Div, Sort::real(), {mkReal("1.0"), mkReal("100.0")}),
                 mkExpr(Op::Div, Sort::real(), {mkReal("1.0"), mkReal("50.0")})})},
        {"real_rat_exact_dec_add",
         mkExpr(Op::Add, Sort::real(), {mkReal("0.1"), mkReal("0.2")})},
        {"real_rat_neg_sub_mul",
         mkExpr(Op::Mul, Sort::real(),
                {mkExpr(Op::Neg, Sort::real(), {mkReal("3/4")}),
                 mkExpr(Op::Sub, Sort::real(), {mkReal("2.5"), mkReal("5.0")})})},
        {"real_rat_cmp_lt",
         mkExpr(Op::Lt, Sort::boolean(), {mkReal("-3/2"), mkReal("-1.25")})},
        {"real_rat_cmp_ge_eq",
         mkExpr(Op::Ge, Sort::boolean(), {mkReal("1/100"), mkReal("0.01")})},
        {"nested_ite_prune_real",
         mkExpr(Op::Ite, Sort::real(),
                {c1,
                 mkExpr(Op::Add, Sort::real(),
                        {r1, mkExpr(Op::Ite, Sort::real(),
                                    {c1, mkReal("1/100"),
                                     mkExpr(Op::Div, Sort::real(),
                                            {mkReal("1.0"), mkReal("0.0")})})}),
                 r1})},
        {"outer_or_guard_ite_prune",
         mkExpr(Op::Ite, Sort::real(),
                {mkExpr(Op::Ite, Sort::boolean(), {c1, mkTrue(), c2}),
                 mkExpr(Op::Ite, Sort::real(),
                        {c1, r1,
                         mkExpr(Op::Ite, Sort::real(),
                                {c2, r2,
                                 mkExpr(Op::Div, Sort::real(), {mkReal("1.0"), mkReal("0.0")})})}),
                 mkReal("0.0")})},
        {"accum_factor_real_add",
         mkExpr(Op::Ite, Sort::real(), {c1, mkExpr(Op::Add, Sort::real(), {r1, r2}), r1})},
        {"accum_factor_bv_sub",
         mkExpr(Op::Ite, Sort::bv(4), {c1, u4, mkExpr(Op::Sub, Sort::bv(4), {u4, v4})})},
#if !FORMALRNM_ASAN_ENABLED
        // Skipped under ASan/LSan: these two unsimplified 32-bit RealToInt cases emit 32-bit
        // `bv2int` (bit weight 2^31) and trigger the upstream Z3 4.16.0 leak in
        // `lp::dioph_eq::imp::undo_fixed_column` (fixed in Z3Prover/z3 PR #10199).
        // Re-enable once ConanCenter packages a Z3 release containing PR #10199.
        {"extract_rtoi32_to_8",
         mkExtract(mkExpr(Op::RealToIntTrunc, Sort::bv(32, true), {r1}), 7, 0)},
        {"narrow_r2i_round32_to_4",
         mkExpr(Op::ZExt, Sort::bv(4, false),
                {mkExpr(Op::RealToIntRound, Sort::bv(32, true), {r1})})},
#endif
    };

    IrSimplifier simplifier;
    for (const auto& [name, orig] : cases) {
        ExprPtr simp = simplifier.simplify(orig);
        REQUIRE(simp != nullptr);
        CHECK(simp->sort == orig->sort);
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "eq_" + name,
            .cond = mkExpr(Op::Eq, Sort::boolean(), {orig, simp}),
            .enable = mkTrue(),
        });
    }

    CHECK(validate(ts).empty());
    auto rep = check(ts, {.depth = 1, .engine = Engine::KInduction, .jobs = 4});
    REQUIRE(rep.results.size() == cases.size());
    for (const auto& r : rep.results) {
        INFO("Equivalence check: " << r.name);
        CHECK(r.status == CheckStatus::Proven);
    }
}
