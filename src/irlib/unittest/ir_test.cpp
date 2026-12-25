// SPDX-License-Identifier: MIT
// Unit tests for the mixed-domain TransitionSystem IR.

#include "ir.hpp"
#include "substitution.hpp"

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

    SECTION("Extract without a bit range is reported") {
        TransitionSystem ts;
        ts.top = "no_range";
        auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input});
        auto idW = ts.addSignal({.name = "w", .sort = Sort::bv(2), .kind = SignalKind::Wire});
        ts.signals[idW].def = mkExpr(Op::Extract, Sort::bv(2), {ts.ref(idX)});
        const auto errs = validate(ts);
        REQUIRE(errs.size() == 1);
        CHECK(errs[0].find("Extract without a bit range") != std::string::npos);
    }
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

TEST_CASE("Substitution replaces signals and keeps sharing", "[ir]") {
    const auto sort = Sort::bv(4);
    const auto a = mkVar(0, sort);
    const auto b = mkVar(1, sort);
    const auto shared = mkExpr(Op::Add, sort, {a, b});
    const auto root = mkExpr(Op::Mul, sort, {shared, shared});
    const auto untouched = mkExpr(Op::Sub, sort, {b, b});

    int lookups = 0;
    Substitution substitution([&](SignalId id) -> ExprPtr {
        ++lookups;
        return id == 0 ? mkBV(3, 4) : nullptr;
    });
    const auto out = substitution.apply(root);
    REQUIRE(out->op == Op::Mul);
    CHECK(out->args[0] == out->args[1]);
    CHECK(out->args[0]->args[0]->op == Op::ConstBV);
    CHECK(out->args[0]->args[1] == b);
    CHECK(lookups == 2);
    CHECK(substitution.apply(untouched) == untouched);
    CHECK(substitution.apply(nullptr) == nullptr);
}
