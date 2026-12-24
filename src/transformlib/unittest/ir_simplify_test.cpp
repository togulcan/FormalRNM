// SPDX-License-Identifier: MIT
// Unit tests for the IR simplifier, hash-consing, and exact constant arithmetic.

#include "ir.hpp"
#include "ir_simplify.hpp"
#include "rational.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace formalrnm::ir;

TEST_CASE("ExprInterner hash-conses structurally identical subtrees", "[ir][simplify]") {
    ExprInterner interner;
    auto a1 = mkExpr(Op::Add, Sort::bv(4), {mkVar(0, Sort::bv(4)), mkBV(1, 4)});
    auto a2 = mkExpr(Op::Add, Sort::bv(4), {mkVar(0, Sort::bv(4)), mkBV(1, 4)});
    REQUIRE(a1.get() != a2.get());

    auto i1 = interner.intern(a1);
    auto i2 = interner.intern(a2);
    CHECK(i1.get() == i2.get());
    CHECK(i1->args[0].get() == i2->args[0].get());
    CHECK(i1->args[1].get() == i2->args[1].get());
    CHECK(interner.uniqueCount() == 3); // Var(0), ConstBV(1), Add

    // Different signedness remains distinct.
    auto s1 = interner.intern(mkBV(1, 4, /*isSigned=*/true));
    CHECK(s1.get() != i1->args[1].get());
}

TEST_CASE("IrSimplifier folds constants, removes 32-bit width noise, and shares DAG nodes",
          "[ir][simplify]") {
    TransitionSystem ts;
    ts.top = "simp_test";
    auto idD = ts.addSignal({.name = "d", .sort = Sort::bv(4), .kind = SignalKind::Input});
    auto idR = ts.addSignal({.name = "r", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idW1 = ts.addSignal({.name = "w1", .sort = Sort::bv(4), .kind = SignalKind::Wire});
    auto idW2 = ts.addSignal({.name = "w2", .sort = Sort::bv(4), .kind = SignalKind::Wire});
    auto idW3 = ts.addSignal({.name = "w3", .sort = Sort::real(), .kind = SignalKind::Wire});
    auto idCmp = ts.addSignal({.name = "cmp", .sort = Sort::boolean(), .kind = SignalKind::Wire});
    auto idZeroDiv = ts.addSignal({.name = "zdiv", .sort = Sort::bv(4), .kind = SignalKind::Wire});

    // Classic slang width noise: zext<4>(zext<32>(d) + 32'd1) -> d + 4'd1
    auto z32d = mkExpr(Op::ZExt, Sort::bv(32, true), {ts.ref(idD)});
    auto add32 = mkExpr(Op::Add, Sort::bv(32, true), {z32d, mkBV(1, 32, true)});
    ts.signals[idW1].def = mkExpr(Op::ZExt, Sort::bv(4), {add32});

    // Separate duplicate construction of d + 4'd1 (plus algebraic +0 noise) must share pointer!
    auto dPlus1 = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idD), mkBV(1, 4)});
    ts.signals[idW2].def = mkExpr(Op::Add, Sort::bv(4), {dPlus1, mkBV(0, 4)});

    // Real algebraic identity: (r * 1.0) + 0.0 -> r
    ts.signals[idW3].def = mkExpr(
        Op::Add, Sort::real(),
        {mkExpr(Op::Mul, Sort::real(), {ts.ref(idR), mkReal("1.0")}), mkReal("0.0")});

    // Widened comparison: zext<32>(d) < 32'd5 -> d < 4'd5
    ts.signals[idCmp].def = mkExpr(Op::Lt, Sort::boolean(),
                                   {mkExpr(Op::ZExt, Sort::bv(32, true), {ts.ref(idD)}),
                                    mkBV(5, 32, true)});

    // Division by zero constant must NOT be folded away (preserves Z3 bvudiv semantics).
    ts.signals[idZeroDiv].def = mkExpr(Op::Div, Sort::bv(4), {mkBV(7, 4), mkBV(0, 4)});

    simplify(ts);
    CHECK(validate(ts).empty());

    // w1 collapsed to direct 4-bit Add(d, 4'd1) with zero ZExt noise!
    REQUIRE(ts.signals[idW1].def->op == Op::Add);
    CHECK(ts.signals[idW1].def->sort == Sort::bv(4));
    CHECK(ts.signals[idW1].def->args[0]->op == Op::Var);
    CHECK(ts.signals[idW1].def->args[1]->op == Op::ConstBV);
    CHECK(ts.signals[idW1].def->args[1]->sort == Sort::bv(4));

    // Hash-consing shared w1 and w2 into the exact same Expr* node!
    CHECK(ts.signals[idW1].def.get() == ts.signals[idW2].def.get());

    // Real identity simplified to direct Var(r).
    CHECK(ts.signals[idW3].def->op == Op::Var);
    CHECK(ts.signals[idW3].def->var() == idR);

    // Comparison narrowed to 4-bit unsigned Lt(d, 4'd5).
    REQUIRE(ts.signals[idCmp].def->op == Op::Lt);
    CHECK(ts.signals[idCmp].def->args[0]->op == Op::Var);
    CHECK(ts.signals[idCmp].def->args[0]->sort == Sort::bv(4));
    CHECK(ts.signals[idCmp].def->args[1]->sort == Sort::bv(4));

    // Div by 0 remained symbolic Div.
    CHECK(ts.signals[idZeroDiv].def->op == Op::Div);
}

TEST_CASE("ExprInterner and IrSimplifier scale linearly on deep diamond DAGs and preserve OOB bounds",
          "[ir][simplify][stress]") {
    TransitionSystem ts;
    ts.top = "diamond_dag_stress";
    auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(8), .kind = SignalKind::Input});
    auto idC = ts.addSignal({.name = "c", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idOut1 = ts.addSignal({.name = "out1", .sort = Sort::bv(8), .kind = SignalKind::Wire});
    auto idOut2 = ts.addSignal({.name = "out2", .sort = Sort::bv(8), .kind = SignalKind::Wire});

    // Build a 14-level shared diamond DAG (2^14 = 16,384 syntactic tree paths) twice
    // independently, with redundant 32-bit extensions wrapped at every level.
    auto buildDiamond = [&]() {
        ExprPtr cur = ts.ref(idX);
        for (int lvl = 0; lvl < 14; ++lvl) {
            auto w32 = mkExpr(Op::ZExt, Sort::bv(32, true), {cur});
            auto inc = mkExpr(Op::ZExt, Sort::bv(8),
                              {mkExpr(Op::Add, Sort::bv(32, true), {w32, mkBV(1, 32, true)})});
            auto dec = mkExpr(Op::ZExt, Sort::bv(8),
                              {mkExpr(Op::Sub, Sort::bv(32, true), {w32, mkBV(1, 32, true)})});
            cur = mkIte(ts.ref(idC), inc, dec);
        }
        return cur;
    };

    ts.signals[idOut1].def = buildDiamond();
    ts.signals[idOut2].def = buildDiamond();
    REQUIRE(ts.signals[idOut1].def.get() != ts.signals[idOut2].def.get());

    IrSimplifier simp;
    simp.simplify(ts);
    CHECK(validate(ts).empty());

    // Both independently constructed 16,384-path DAGs collapse to the EXACT same canonical root!
    CHECK(ts.signals[idOut1].def.get() == ts.signals[idOut2].def.get());
    // Unique node count stays linear in depth (~60 nodes instead of 16,384+).
    CHECK(simp.interner().uniqueCount() < 120);
    // All 32-bit zext noise is completely gone from the dumped IR!
    CHECK(dump(ts).find("zext<32>") == std::string::npos);
}

TEST_CASE("SmallRat exact arithmetic and IrSimplifier Real/ITE pruning rules",
          "[ir][simplify][real]") {
    // 1. SmallRat parsing (decimal, fraction, scientific) & overflow-safe arithmetic.
    auto r1 = parseSmallReal("1.0");
    auto r100 = parseSmallReal("100.0");
    auto rSci = parseSmallReal("1e-2");
    auto rNegSci = parseSmallReal("-2.5E+2");
    REQUIRE(r1.has_value());
    REQUIRE(r100.has_value());
    REQUIRE(rSci.has_value());
    REQUIRE(rNegSci.has_value());

    auto inv100 = divSmallRat(*r1, *r100);
    REQUIRE(inv100.has_value());
    CHECK(formatSmallRat(*inv100) == "1/100");
    CHECK(formatSmallRat(*rSci) == "1/100");
    CHECK(formatSmallRat(*rNegSci) == "-250.0");

    auto sum = addSmallRat(*inv100, *inv100);
    REQUIRE(sum.has_value());
    CHECK(formatSmallRat(*sum) == "1/50");

    // Division by zero and int64 overflow fail cleanly with std::nullopt (no UB).
    CHECK_FALSE(divSmallRat(*r1, SmallRat{0, 1}).has_value());
    auto huge = parseSmallReal("9223372036854775807");
    REQUIRE(huge.has_value());
    CHECK_FALSE(addSmallRat(*huge, SmallRat{1, 1}).has_value());
    CHECK_FALSE(mulSmallRat(*huge, SmallRat{2, 1}).has_value());

    // 2. IrSimplifier folds ConstReal arithmetic, prunes dead /0.0 branches, and preserves live /0.0.
    TransitionSystem ts;
    ts.top = "real_ite_prune";
    auto idC1 = ts.addSignal({.name = "c1", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idC2 = ts.addSignal({.name = "c2", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idX = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idFold = ts.addSignal({.name = "w_fold", .sort = Sort::real(), .kind = SignalKind::Wire});
    auto idDead = ts.addSignal({.name = "w_dead", .sort = Sort::real(), .kind = SignalKind::Wire});
    auto idGuard = ts.addSignal({.name = "w_guard", .sort = Sort::real(), .kind = SignalKind::Wire});
    auto idLive0 = ts.addSignal({.name = "w_live0", .sort = Sort::real(), .kind = SignalKind::Wire});

    auto c1 = ts.ref(idC1);
    auto c2 = ts.ref(idC2);
    auto x = ts.ref(idX);

    // (1.0 / 100.0) + (1.0 / 100.0) -> 1/50
    auto d100 = mkExpr(Op::Div, Sort::real(), {mkReal("1.0"), mkReal("100.0")});
    ts.signals[idFold].def = mkExpr(Op::Add, Sort::real(), {d100, d100});

    // Raw nested ITE bypassing mkIte: ite(c1, x + ite(c1, 1/100, 1/0.0), x) -> x + ite(c1, 1/100, 0.0)
    auto deadDiv0 = mkExpr(Op::Div, Sort::real(), {mkReal("1.0"), mkReal("0.0")});
    auto innerIte = mkExpr(Op::Ite, Sort::real(), {c1, d100, deadDiv0});
    auto xPlusInner = mkExpr(Op::Add, Sort::real(), {x, innerIte});
    ts.signals[idDead].def = mkExpr(Op::Ite, Sort::real(), {c1, xPlusInner, x});

    // Outer guard reduction: ite(ite(c1, 1, c2), ite(c1, 50.0, ite(c2, 100.0, 1/0.0)), 0.0)
    // -> ite(c1, 50.0, ite(c2, 100.0, 0.0)) (dead 1/0.0 eliminated!)
    auto condOr = mkExpr(Op::Ite, Sort::boolean(), {c1, mkTrue(), c2});
    auto bodyIte = mkExpr(Op::Ite, Sort::real(),
                          {c1, mkReal("50.0"),
                           mkExpr(Op::Ite, Sort::real(), {c2, mkReal("100.0"), deadDiv0})});
    ts.signals[idGuard].def = mkExpr(Op::Ite, Sort::real(), {condOr, bodyIte, mkReal("0.0")});

    // Live division by zero (0.0 / 0.0) MUST stay symbolic Div!
    ts.signals[idLive0].def = mkExpr(Op::Div, Sort::real(), {mkReal("0.0"), mkReal("0.0")});

    simplify(ts);
    CHECK(validate(ts).empty());

    REQUIRE(ts.signals[idFold].def->op == Op::ConstReal);
    CHECK(ts.signals[idFold].def->text() == "1/50");

    // Dead 1/0.0 completely eliminated from both w_dead and w_guard!
    CHECK(toString(ts, ts.signals[idDead].def).find("0.0)") != std::string::npos);
    CHECK(toString(ts, ts.signals[idDead].def).find("/ 0.0") == std::string::npos);
    CHECK(toString(ts, ts.signals[idGuard].def).find("/ 0.0") == std::string::npos);
    CHECK(toString(ts, ts.signals[idGuard].def).find("100.0") != std::string::npos);

    // Live 0.0 / 0.0 remained symbolic Div.
    CHECK(ts.signals[idLive0].def->op == Op::Div);
}
