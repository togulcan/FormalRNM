// SPDX-License-Identifier: MIT
// Unit tests for the mixed-domain TransitionSystem IR.

#include "ir.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace formalrnm::ir;

TEST_CASE("Sort constructors, equality, and string formatting", "[ir]") {
    CHECK(Sort::boolean() == Sort::bv(1, false));
    CHECK(Sort::bv(8, false) == Sort::bv(8, false));
    CHECK_FALSE(Sort::bv(8, false) == Sort::bv(8, true));
    CHECK_FALSE(Sort::bv(8, false) == Sort::bv(16, false));
    CHECK_FALSE(Sort::bv(1, false) == Sort::real());
    CHECK(Sort::real() == Sort::real());

    CHECK(Sort::boolean().isBV());
    CHECK_FALSE(Sort::boolean().isReal());
    CHECK(Sort::real().isReal());
    CHECK_FALSE(Sort::real().isBV());

    CHECK(Sort::bv(1, false).str() == "bv1");
    CHECK(Sort::bv(8, true).str() == "sbv8");
    CHECK(Sort::real().str() == "real");
}

TEST_CASE("Expr literal builders and constBool", "[ir]") {
    auto t = mkTrue();
    auto f = mkFalse();
    REQUIRE(t->constBool().has_value());
    REQUIRE(f->constBool().has_value());
    CHECK(*t->constBool() == true);
    CHECK(*f->constBool() == false);
    CHECK(t->isConst());
    CHECK(f->isConst());

    auto bv4 = mkBV(0b1010, 4);
    CHECK(bv4->sort == Sort::bv(4));
    CHECK_FALSE(bv4->constBool().has_value()); // width != 1
    REQUIRE(bv4->bits().size() == 4);
    // LSB first: 0, 1, 0, 1
    CHECK(bv4->bits()[0] == false);
    CHECK(bv4->bits()[1] == true);
    CHECK(bv4->bits()[2] == false);
    CHECK(bv4->bits()[3] == true);

    auto r = mkReal("2.52");
    CHECK(r->isConst());
    CHECK(r->sort.isReal());
    CHECK(r->text() == "2.52");
    CHECK_FALSE(r->constBool().has_value());
}

TEST_CASE("Boolean expression builders perform constant folding", "[ir]") {
    auto x = mkVar(0, Sort::boolean());
    auto y = mkVar(1, Sort::boolean());

    SECTION("mkNot") {
        CHECK(*mkNot(mkTrue())->constBool() == false);
        CHECK(*mkNot(mkFalse())->constBool() == true);
        auto nx = mkNot(x);
        CHECK(nx->op == Op::LogNot);
        CHECK(nx->args.size() == 1);
    }

    SECTION("mkAnd") {
        CHECK(mkAnd(mkTrue(), x) == x);
        CHECK(mkAnd(x, mkTrue()) == x);
        CHECK(*mkAnd(mkFalse(), x)->constBool() == false);
        CHECK(*mkAnd(x, mkFalse())->constBool() == false);
        CHECK(mkAnd(x, y)->op == Op::LogAnd);
    }

    SECTION("mkOr") {
        CHECK(*mkOr(mkTrue(), x)->constBool() == true);
        CHECK(*mkOr(x, mkTrue())->constBool() == true);
        CHECK(mkOr(mkFalse(), x) == x);
        CHECK(mkOr(x, mkFalse()) == x);
        CHECK(mkOr(x, y)->op == Op::LogOr);
    }

    SECTION("mkImplies") {
        CHECK(*mkImplies(mkFalse(), x)->constBool() == true);
        CHECK(mkImplies(mkTrue(), x) == x);
        CHECK(*mkImplies(x, mkTrue())->constBool() == true);
    }

    SECTION("mkIte") {
        auto a = mkVar(2, Sort::real());
        auto b = mkVar(3, Sort::real());
        CHECK(mkIte(mkTrue(), a, b) == a);
        CHECK(mkIte(mkFalse(), a, b) == b);
        CHECK(mkIte(x, a, a) == a);

        auto ite = mkIte(x, a, b);
        CHECK(ite->op == Op::Ite);
        CHECK(ite->sort == Sort::real());
        REQUIRE(ite->args.size() == 3);
    }
}

TEST_CASE("TransitionSystem signal registry and property filtering", "[ir]") {
    TransitionSystem ts;
    ts.top = "mini_dac";

    auto idCode = ts.addSignal({.name = "code", .sort = Sort::bv(4), .kind = SignalKind::Input, .isTopPort = true});
    auto idVout = ts.addSignal({.name = "vout", .sort = Sort::real(), .kind = SignalKind::Wire, .isTopPort = true});
    auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});

    CHECK(ts.find("code") == idCode);
    CHECK(ts.find("vout") == idVout);
    CHECK(ts.find("cnt") == idCnt);
    CHECK_FALSE(ts.find("missing").has_value());

    auto codeRef = ts.ref(idCode);
    CHECK(codeRef->op == Op::Var);
    CHECK(codeRef->var() == idCode);
    CHECK(codeRef->sort == Sort::bv(4));

    auto codeReal = mkExpr(Op::IntToReal, Sort::real(), {codeRef});
    ts.signals[idVout].def = mkExpr(Op::Mul, Sort::real(), {codeReal, mkReal("0.1")});
    ts.signals[idCnt].init = mkBV(0, 4);
    ts.signals[idCnt].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});

    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_bound",
        .cond = mkExpr(Op::Le, Sort::boolean(), {ts.ref(idVout), mkReal("2.0")}),
        .enable = mkTrue(),
        .location = "mini.sv:10",
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_ok",
        .cond = mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idVout), mkReal("0.0")}),
        .enable = mkTrue(),
        .location = "mini.sv:12",
    });
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_hit",
        .cond = mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idVout), mkReal("1.0")}),
        .enable = mkTrue(),
        .location = "mini.sv:14",
    });

    CHECK(ts.assumes().size() == 1);
    CHECK(ts.assumes()[0]->name == "a_bound");
    CHECK(ts.asserts().size() == 1);
    CHECK(ts.asserts()[0]->name == "p_ok");
    CHECK(ts.covers().size() == 1);
    CHECK(ts.covers()[0]->name == "c_hit");
    CHECK(ts.checkables().size() == 2);

    // Pretty-printer smoke checks
    auto exprStr = toString(ts, ts.signals[idVout].def);
    CHECK(exprStr == "($itor(code) * 0.1)");

    auto dumped = dump(ts);
    CHECK(dumped.find("transition system 'mini_dac'") != std::string::npos);
    CHECK(dumped.find("input bv4 code") != std::string::npos);
    CHECK(dumped.find("wire real vout = ($itor(code) * 0.1)") != std::string::npos);
    CHECK(dumped.find("state bv4 cnt") != std::string::npos);
    CHECK(dumped.find("assume a_bound:") != std::string::npos);
    CHECK(dumped.find("assert p_ok:") != std::string::npos);
    CHECK(dumped.find("cover c_hit:") != std::string::npos);

    // Direct IrPrinter usage matches free-function wrappers.
    IrPrinter printer(ts);
    CHECK(printer.formatExpr(ts.signals[idVout].def) == exprStr);
    CHECK(printer.dump() == dumped);
    CHECK(validate(ts).empty());
    CHECK_NOTHROW(validateOrThrow(ts));
}

TEST_CASE("IrValidator catches combinational loops, missing defs, and sort mismatches", "[ir]") {
    SECTION("valid sequential self-loop through State passes") {
        TransitionSystem ts;
        ts.top = "seq_loop_ok";
        auto idQ = ts.addSignal({.name = "q", .sort = Sort::bv(4), .kind = SignalKind::State});
        auto idW = ts.addSignal({.name = "w", .sort = Sort::bv(4), .kind = SignalKind::Wire});
        ts.signals[idW].def = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idQ), mkBV(1, 4)});
        ts.signals[idQ].next = ts.ref(idW);
        CHECK(validate(ts).empty());
    }

    SECTION("combinational self-loop on Wire is rejected") {
        TransitionSystem ts;
        ts.top = "comb_self_loop";
        auto idL = ts.addSignal({.name = "l", .sort = Sort::bv(4), .kind = SignalKind::Wire});
        auto idEn = ts.addSignal({.name = "en", .sort = Sort::boolean(), .kind = SignalKind::Input});
        auto idD = ts.addSignal({.name = "d", .sort = Sort::bv(4), .kind = SignalKind::Input});
        ts.signals[idL].def = mkIte(ts.ref(idEn), ts.ref(idD), ts.ref(idL));
        auto errs = validate(ts);
        REQUIRE_FALSE(errs.empty());
        CHECK(errs[0].find("combinational loop") != std::string::npos);
        CHECK_THROWS_AS(validateOrThrow(ts), IrValidationError);
    }

    SECTION("multi-wire combinational cycle is rejected") {
        TransitionSystem ts;
        ts.top = "comb_cycle";
        auto idA = ts.addSignal({.name = "a", .sort = Sort::boolean(), .kind = SignalKind::Wire});
        auto idB = ts.addSignal({.name = "b", .sort = Sort::boolean(), .kind = SignalKind::Wire});
        ts.signals[idA].def = mkNot(ts.ref(idB));
        ts.signals[idB].def = ts.ref(idA);
        auto errs = validate(ts);
        REQUIRE_FALSE(errs.empty());
        CHECK(errs[0].find("combinational loop") != std::string::npos);
    }

    SECTION("Wire without def, sort mismatch, and invalid Extract are rejected") {
        TransitionSystem ts;
        ts.top = "bad_ir";
        auto idW = ts.addSignal({.name = "w_undef", .sort = Sort::real(), .kind = SignalKind::Wire});
        auto idS = ts.addSignal({.name = "s_bad", .sort = Sort::bv(4), .kind = SignalKind::State});
        ts.signals[idS].next = mkReal("1.0");
        auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input});
        auto idW2 = ts.addSignal({.name = "w_ext", .sort = Sort::bv(2), .kind = SignalKind::Wire});
        ts.signals[idW2].def = mkExtract(ts.ref(idX), 5, 4); // OOB for 4-bit x
        (void)idW;

        auto errs = validate(ts);
        CHECK(errs.size() >= 3);
        CHECK_THROWS_AS(validateOrThrow(ts), IrValidationError);
    }
}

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

TEST_CASE("TransitionSystem::hasState detects State signals", "[ir]") {
    TransitionSystem withState;
    withState.addSignal({.name = "q", .sort = Sort::bv(4), .kind = SignalKind::State});
    CHECK(withState.hasState());

    TransitionSystem combOnly;
    combOnly.addSignal({.name = "a", .sort = Sort::bv(4), .kind = SignalKind::Input});
    combOnly.addSignal({.name = "b", .sort = Sort::bv(4), .kind = SignalKind::Wire});
    CHECK_FALSE(combOnly.hasState());
}

TEST_CASE("mkExtract simplifies full-width, nested Extract, and Concat slices", "[ir]") {
    auto a = mkVar(0, Sort::bv(4));
    auto b = mkVar(1, Sort::bv(4));
    auto cat = mkExpr(Op::Concat, Sort::bv(8), {a, b});

    CHECK(mkExtract(a, 3, 0) == a);
    CHECK(mkExtract(cat, 7, 4) == a);
    CHECK(mkExtract(cat, 3, 0) == b);

    auto mid = mkExtract(cat, 5, 2);
    REQUIRE(mid->op == Op::Concat);
    REQUIRE(mid->args.size() == 2);
    CHECK(mid->args[0]->op == Op::Extract);
    CHECK(mid->args[0]->args[0] == a);
    CHECK(mid->args[0]->hi() == 1);
    CHECK(mid->args[0]->lo() == 0);
    CHECK(mid->args[1]->op == Op::Extract);
    CHECK(mid->args[1]->args[0] == b);
    CHECK(mid->args[1]->hi() == 3);
    CHECK(mid->args[1]->lo() == 2);

    auto nested = mkExtract(mkExtract(a, 3, 1), 1, 0);
    CHECK(nested->op == Op::Extract);
    CHECK(nested->args[0] == a);
    CHECK(nested->hi() == 2);
    CHECK(nested->lo() == 1);
}
