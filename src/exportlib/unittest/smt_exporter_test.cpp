// SPDX-License-Identifier: MIT
// Unit tests for SMT-LIB2, VMT, and CHC-SMT2 (Horn) export with real Z3 / Spacer round-trip checks.

#include "bmc.hpp"
#include "smt_exporter.hpp"

#include <catch2/catch_test_macros.hpp>
#include <z3++.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace formalrnm;
using namespace formalrnm::ir;

namespace {

/// Evaluates a full SMT-LIB2 script through Z3's built-in SMT-LIB2 interpreter
/// (including `(set-logic HORN)` -> Z3 Spacer) and verifies zero parse/type errors.
std::string evalWithZ3(const std::string& smtScript) {
    z3::context ctx;
    Z3_string raw = Z3_eval_smtlib2_string(ctx, smtScript.c_str());
    REQUIRE(raw != nullptr);
    std::string out(raw);
    INFO("SMT script:\n" << smtScript << "\nZ3 output:\n" << out);
    CHECK(out.find("error") == std::string::npos);
    CHECK(out.find("Error") == std::string::npos);
    return out;
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
        s.pop_back();
    while (!s.empty() && (s.front() == '\n' || s.front() == '\r' || s.front() == ' '))
        s.erase(s.begin());
    return s;
}

/// Builds a saturating 4-bit counter (`cnt`: 0 -> 1 -> 2 -> 3 -> 4 -> 4...) with a safe
/// property (`cnt <= 4`), a failing property (`cnt < 3`), a reachable cover (`cnt == 3`),
/// an unreachable cover (`cnt == 7`), and an unused dead signal (`dead_sig`) to test COI.
TransitionSystem makeCounterTs() {
    TransitionSystem ts;
    ts.top = "counter_dut";

    auto idEn = ts.addSignal({.name = "en", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4, false), .kind = SignalKind::State});
    auto idLim = ts.addSignal({.name = "at_max", .sort = Sort::boolean(), .kind = SignalKind::Wire});
    ts.addSignal({.name = "dead_sig", .sort = Sort::bv(16, false), .kind = SignalKind::Input});

    auto en = ts.ref(idEn);
    auto cnt = ts.ref(idCnt);
    auto atMax = ts.ref(idLim);

    ts.signals[idLim].def = mkExpr(Op::Ge, Sort::boolean(), {cnt, mkBV(4, 4)});
    ts.signals[idCnt].init = mkBV(0, 4);
    ts.signals[idCnt].next =
        mkIte(en, mkIte(atMax, cnt, mkExpr(Op::Add, Sort::bv(4), {cnt, mkBV(1, 4)})), cnt);

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_bounded",
        .cond = mkExpr(Op::Le, Sort::boolean(), {cnt, mkBV(4, 4)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_lt3_fail",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {cnt, mkBV(3, 4)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_reach_3",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {cnt, mkBV(3, 4)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_unreach_7",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {cnt, mkBV(7, 4)}),
        .enable = mkTrue(),
    });
    return ts;
}

/// Builds a linear Real slew-rate limiter (`v` starts at 0, steps by `dv in [-1/2, +1/2]`,
/// clamped to `[-2.5, 2.5]`) to exercise exact rational Real literals and `QF_LRA`.
TransitionSystem makeRealSlewTs() {
    TransitionSystem ts;
    ts.top = "real_slew";

    auto idDv = ts.addSignal({.name = "dv", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idV = ts.addSignal({.name = "u_ana.vout[0]", .sort = Sort::real(), .kind = SignalKind::State});
    auto idCand = ts.addSignal({.name = "cand", .sort = Sort::real(), .kind = SignalKind::Wire});

    auto dv = ts.ref(idDv);
    auto v = ts.ref(idV);
    auto cand = ts.ref(idCand);

    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_dv_range",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {dv, mkReal("-1/2")}),
                      mkExpr(Op::Le, Sort::boolean(), {dv, mkReal("1/2")})),
        .enable = mkTrue(),
    });

    ts.signals[idCand].def = mkExpr(Op::Add, Sort::real(), {v, dv});
    ts.signals[idV].init = mkReal("0.0");
    ts.signals[idV].next =
        mkIte(mkExpr(Op::Gt, Sort::boolean(), {cand, mkReal("2.5")}), mkReal("2.5"),
              mkIte(mkExpr(Op::Lt, Sort::boolean(), {cand, mkReal("-2.5")}), mkReal("-2.5"), cand));

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_real_safe",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {v, mkReal("-2.5")}),
                      mkExpr(Op::Le, Sort::boolean(), {v, mkReal("2.5")})),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_real_too_tight",
        .cond = mkExpr(Op::Le, Sort::boolean(), {v, mkReal("0.75")}),
        .enable = mkTrue(),
    });
    return ts;
}

} // namespace

TEST_CASE("parseSmtFormat and toString round-trip all supported formats", "[smt]") {
    CHECK(std::string(toString(SmtFormat::Smt2)) == "smt2");
    CHECK(std::string(toString(SmtFormat::Vmt)) == "vmt");
    CHECK(std::string(toString(SmtFormat::Chc)) == "chc");

    CHECK(parseSmtFormat("smt2") == SmtFormat::Smt2);
    CHECK(parseSmtFormat("SMT-LIB2") == SmtFormat::Smt2);
    CHECK(parseSmtFormat("vmt") == SmtFormat::Vmt);
    CHECK(parseSmtFormat("chc") == SmtFormat::Chc);
    CHECK(parseSmtFormat("HORN") == SmtFormat::Chc);
    CHECK_THROWS_AS(parseSmtFormat("btor2"), std::invalid_argument);
}

TEST_CASE("SmtExporter Smt2 format round-trips through Z3 for BV, Real, Covers, and COI", "[smt]") {
    auto bvTs = makeCounterTs();

    // 1. Safe assertion -> UNSAT up to depth 6, logic QF_BV, COI drops dead_sig.
    std::string smtSafe = exportSmt(
        bvTs, {.format = SmtFormat::Smt2, .depth = 6, .property = "p_bounded", .enableCoi = true});
    CHECK(smtSafe.find("(set-logic QF_BV)") != std::string::npos);
    CHECK(smtSafe.find("dead_sig") == std::string::npos);
    CHECK(trim(evalWithZ3(smtSafe)) == "unsat");

    // Without COI, dead_sig is retained.
    std::string smtNoCoi = exportSmt(
        bvTs, {.format = SmtFormat::Smt2, .depth = 6, .property = "p_bounded", .enableCoi = false});
    CHECK(smtNoCoi.find("dead_sig@0") != std::string::npos);
    CHECK(trim(evalWithZ3(smtNoCoi)) == "unsat");

    // 2. Failing assertion -> SAT within depth 5 (reaches cnt == 3 at cycle 3), UNSAT at depth 3.
    std::string smtFail = exportSmt(
        bvTs, {.format = SmtFormat::Smt2, .depth = 5, .property = "p_lt3_fail", .enableCoi = true});
    CHECK(trim(evalWithZ3(smtFail)) == "sat");

    std::string smtFailShort = exportSmt(
        bvTs, {.format = SmtFormat::Smt2, .depth = 3, .property = "p_lt3_fail", .enableCoi = true});
    CHECK(trim(evalWithZ3(smtFailShort)) == "unsat");

    // 3. Cover properties -> SAT when reachable, UNSAT when unreachable.
    std::string smtCovHit = exportSmt(
        bvTs, {.format = SmtFormat::Smt2, .depth = 5, .property = "c_reach_3", .enableCoi = true});
    CHECK(trim(evalWithZ3(smtCovHit)) == "sat");

    std::string smtCovMiss = exportSmt(
        bvTs,
        {.format = SmtFormat::Smt2, .depth = 5, .property = "c_unreach_7", .enableCoi = true});
    CHECK(trim(evalWithZ3(smtCovMiss)) == "unsat");

    // 4. Linear Real slew-rate system -> QF_LRA, quoted hierarchical/bracketed names, exact rationals.
    auto realTs = makeRealSlewTs();
    std::string smtRealSafe = exportSmt(
        realTs, {.format = SmtFormat::Smt2, .depth = 5, .property = "p_real_safe"});
    CHECK(smtRealSafe.find("(set-logic QF_LRA)") != std::string::npos);
    CHECK(smtRealSafe.find("|u_ana.vout[0]@0|") != std::string::npos);
    CHECK(smtRealSafe.find("(- (/ 1.0 2.0))") != std::string::npos);
    CHECK(trim(evalWithZ3(smtRealSafe)) == "unsat");

    std::string smtRealFail = exportSmt(
        realTs, {.format = SmtFormat::Smt2, .depth = 5, .property = "p_real_too_tight"});
    CHECK(trim(evalWithZ3(smtRealFail)) == "sat");
}

TEST_CASE("SmtExporter handles mixed BV+Real bridges, wide shifts, div-by-zero, and shared DAGs",
          "[smt]") {
    TransitionSystem ts;
    ts.top = "mixed_edge_ops";

    auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(8, false), .kind = SignalKind::Input});
    auto idS = ts.addSignal({.name = "s", .sort = Sort::bv(8, true), .kind = SignalKind::Input});
    auto idSh = ts.addSignal({.name = "sh", .sort = Sort::bv(32, false), .kind = SignalKind::Input});
    auto idR = ts.addSignal({.name = "r", .sort = Sort::real(), .kind = SignalKind::Input});

    auto x = ts.ref(idX);
    auto s = ts.ref(idS);
    auto sh = ts.ref(idSh);
    auto r = ts.ref(idR);

    // 1. Unsigned AShr (8'h80 >>> 1 == 8'h40) + wide shift saturation (8'hFF >> 32'd256 == 0).
    auto uAshr = mkExpr(Op::AShr, Sort::bv(8, false), {mkBV(0x80, 8, false), mkBV(1, 32, false)});
    auto wideLshr = mkExpr(Op::LShr, Sort::bv(8, false), {mkBV(0xFF, 8, false), mkBV(256, 32)});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_shift_semantics",
        .cond = mkAnd(mkExpr(Op::Eq, Sort::boolean(), {uAshr, mkBV(0x40, 8)}),
                      mkExpr(Op::Eq, Sort::boolean(), {wideLshr, mkBV(0, 8)})),
        .enable = mkTrue(),
    });

    // 2. BV div-by-zero must be unconstrained (claiming x / 0 == 8'hFF MUST be SAT / falsifiable).
    auto divZero = mkExpr(Op::Div, Sort::bv(8, false), {x, mkBV(0, 8)});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_div0_not_fixed",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {divZero, mkBV(0xFF, 8)}),
        .enable = mkTrue(),
    });

    // 3. Mixed BV <-> Real domain bridges (signed $itor + $rtoi trunc + round half away from zero).
    auto truncNeg = mkExpr(Op::RealToIntTrunc, Sort::bv(8, true), {mkReal("-2.5")});
    auto roundNeg = mkExpr(Op::RealToIntRound, Sort::bv(8, true), {mkReal("-2.5")});
    auto backReal = mkExpr(Op::IntToReal, Sort::real(), {roundNeg});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_domain_bridges",
        .cond = mkAnd(
            mkExpr(Op::Eq, Sort::boolean(), {truncNeg, mkBV(static_cast<uint64_t>(-2), 8, true)}),
            mkExpr(Op::Eq, Sort::boolean(), {backReal, mkReal("-3.0")})),
        .enable = mkTrue(),
    });

    // 4. Shared expression DAG of depth 24 (2^24 tree size if unmemoized).
    ExprPtr dag = x;
    for (int i = 0; i < 24; ++i)
        dag = mkExpr(Op::BitXor, Sort::bv(8, false), {dag, dag});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_shared_dag",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {dag, mkBV(0, 8)}),
        .enable = mkTrue(),
    });

    (void)s;
    (void)sh;
    (void)r;

    CHECK(trim(evalWithZ3(exportSmt(
              ts, {.format = SmtFormat::Smt2, .depth = 1, .property = "p_shift_semantics"}))) ==
          "unsat");
    CHECK(trim(evalWithZ3(exportSmt(
              ts, {.format = SmtFormat::Smt2, .depth = 1, .property = "p_div0_not_fixed"}))) ==
          "sat");

    std::string smtBridge =
        exportSmt(ts, {.format = SmtFormat::Smt2, .depth = 1, .property = "p_domain_bridges"});
    CHECK(smtBridge.find("(set-logic ALL)") != std::string::npos);
    CHECK(smtBridge.find("ubv_to_int") != std::string::npos);
    CHECK(trim(evalWithZ3(smtBridge)) == "unsat");

    std::string smtDag =
        exportSmt(ts, {.format = SmtFormat::Smt2, .depth = 1, .property = "p_shared_dag"});
    // Memoized DAG export must stay tiny (< 8 KB, not 2^24 bytes!).
    CHECK(smtDag.size() < 8192);
    CHECK(smtDag.find("(define-fun ") != std::string::npos);
    CHECK(trim(evalWithZ3(smtDag)) == "unsat");
}

TEST_CASE("SmtExporter VMT format emits valid nuXmv/ic3ia annotations parsed cleanly by Z3",
          "[smt][vmt]") {
    auto bvTs = makeCounterTs();
    std::string vmtBv =
        exportSmt(bvTs, {.format = SmtFormat::Vmt, .property = "p_bounded", .enableCoi = true});

    CHECK(vmtBv.find("(set-logic QF_BV)") != std::string::npos);
    CHECK(vmtBv.find(":next cnt.next") != std::string::npos);
    CHECK(vmtBv.find(":init true") != std::string::npos);
    CHECK(vmtBv.find(":trans true") != std::string::npos);
    CHECK(vmtBv.find(":invar-property 0") != std::string::npos);
    CHECK(vmtBv.find("(define-fun at_max () (_ BitVec 1)") != std::string::npos);
    CHECK(vmtBv.find("dead_sig") == std::string::npos);
    // Z3 parses and type-checks the entire VMT file (including SMT-LIB2 annotations).
    evalWithZ3(vmtBv);

    auto realTs = makeRealSlewTs();
    std::string vmtReal = exportSmt(realTs, {.format = SmtFormat::Vmt, .property = "p_real_safe"});
    CHECK(vmtReal.find("(set-logic QF_LRA)") != std::string::npos);
    CHECK(vmtReal.find(":next |u_ana.vout[0].next|") != std::string::npos);
    CHECK(vmtReal.find(":invar-property 0") != std::string::npos);
    evalWithZ3(vmtReal);
}

TEST_CASE("SmtExporter CHC format solves directly with Z3 Spacer for BV, Real, Covers, and Stateless",
          "[smt][chc]") {
    // 1. BV counter: safe invariant -> Spacer returns SAT (inductive invariant found).
    auto bvTs = makeCounterTs();
    std::string chcSafe =
        exportSmt(bvTs, {.format = SmtFormat::Chc, .property = "p_bounded", .enableCoi = true});
    CHECK(chcSafe.find("(set-logic HORN)") != std::string::npos);
    CHECK(chcSafe.find("(declare-fun Inv ((_ BitVec 4)) Bool)") != std::string::npos);
    CHECK(trim(evalWithZ3(chcSafe)) == "sat");

    // 2. BV counter: buggy assertion -> Spacer returns UNSAT (counterexample exists).
    std::string chcUnsafe =
        exportSmt(bvTs, {.format = SmtFormat::Chc, .property = "p_lt3_fail", .enableCoi = true});
    CHECK(trim(evalWithZ3(chcUnsafe)) == "unsat");

    // 3. BV counter: reachable cover -> UNSAT; unreachable cover -> SAT.
    std::string chcCovReach =
        exportSmt(bvTs, {.format = SmtFormat::Chc, .property = "c_reach_3", .enableCoi = true});
    CHECK(trim(evalWithZ3(chcCovReach)) == "unsat");

    std::string chcCovUnreach =
        exportSmt(bvTs, {.format = SmtFormat::Chc, .property = "c_unreach_7", .enableCoi = true});
    CHECK(trim(evalWithZ3(chcCovUnreach)) == "sat");

    // 4. Linear Real slew-rate system -> Spacer proves safety (SAT) and refutes tight bound (UNSAT).
    auto realTs = makeRealSlewTs();
    std::string chcRealSafe =
        exportSmt(realTs, {.format = SmtFormat::Chc, .property = "p_real_safe"});
    CHECK(trim(evalWithZ3(chcRealSafe)) == "sat");

    std::string chcRealUnsafe =
        exportSmt(realTs, {.format = SmtFormat::Chc, .property = "p_real_too_tight"});
    CHECK(trim(evalWithZ3(chcRealUnsafe)) == "unsat");

    // 5. Stateless combinational system (0 state vars, 0-ary Inv, no empty `(forall () ...)`).
    TransitionSystem combTs;
    combTs.top = "comb_only";
    auto idA = combTs.addSignal({.name = "a", .sort = Sort::bv(4), .kind = SignalKind::Input});
    combTs.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_xor_zero",
        .cond = mkExpr(Op::Eq, Sort::boolean(),
                       {mkExpr(Op::BitXor, Sort::bv(4), {combTs.ref(idA), combTs.ref(idA)}),
                        mkBV(0, 4)}),
        .enable = mkTrue(),
    });
    std::string chcComb = exportSmt(combTs, {.format = SmtFormat::Chc});
    CHECK(chcComb.find("(declare-fun Inv () Bool)") != std::string::npos);
    CHECK(chcComb.find("(forall ()") == std::string::npos);
    CHECK(trim(evalWithZ3(chcComb)) == "sat");
}

TEST_CASE("SmtExporter writeFile and error handling", "[smt]") {
    auto ts = makeCounterTs();

    CHECK_THROWS_AS(exportSmt(ts, {.format = SmtFormat::Smt2, .depth = 0}), std::invalid_argument);
    CHECK_THROWS_AS(exportSmt(ts, {.format = SmtFormat::Smt2, .property = "does_not_exist"}),
                    std::runtime_error);

    auto outPath = std::filesystem::temp_directory_path() / "formalrnm_smt_export_test.smt2";
    std::error_code ec;
    std::filesystem::remove(outPath, ec);

    REQUIRE_NOTHROW(writeSmtFile(outPath.string(), ts,
                                 {.format = SmtFormat::Smt2, .depth = 4, .property = "p_bounded"}));
    REQUIRE(std::filesystem::exists(outPath));

    std::ifstream is(outPath);
    std::string text((std::istreambuf_iterator<char>(is)), std::istreambuf_iterator<char>());
    CHECK(trim(evalWithZ3(text)) == "unsat");

    std::filesystem::remove(outPath, ec);
    CHECK_THROWS(writeSmtFile("/nonexistent_dir_formalrnm/out.smt2", ts));
}

TEST_CASE("Assumptions that end every trace do not hide earlier hits in exported scripts",
          "[smt]") {
    // cnt = 0, 1, 2, ... and `assume cnt < 3`: no trace is longer than three cycles.
    TransitionSystem ts;
    ts.top = "dead_end";
    const auto id =
        ts.addSignal({.name = "cnt", .sort = Sort::bv(3, false), .kind = SignalKind::State});
    const auto cnt = ts.ref(id);
    ts.signals[id].init = mkBV(0, 3);
    ts.signals[id].next = mkExpr(Op::Add, Sort::bv(3, false), {cnt, mkBV(1, 3)});
    const auto add = [&](Property::Kind kind, const char* name, ExprPtr cond) {
        ts.properties.push_back({.kind = kind, .name = name, .cond = std::move(cond)});
    };
    const auto cmp = [&](Op op, uint64_t value) {
        return mkExpr(op, Sort::boolean(), {cnt, mkBV(value, 3)});
    };
    add(Property::Kind::Assume, "m_stop", cmp(Op::Lt, 3));
    add(Property::Kind::Assert, "a_not_one", cmp(Op::Ne, 1));
    add(Property::Kind::Assert, "a_not_four", cmp(Op::Ne, 4));
    add(Property::Kind::Cover, "c_two", cmp(Op::Eq, 2));
    add(Property::Kind::Cover, "c_four", cmp(Op::Eq, 4));

    const auto smt2 = [&](const char* name, uint32_t depth, bool assumes = true) {
        return trim(evalWithZ3(exportSmt(ts, {.format = SmtFormat::Smt2,
                                              .depth = depth,
                                              .property = name,
                                              .includeAssumes = assumes})));
    };
    CHECK(smt2("a_not_one", 1) == "unsat");
    CHECK(smt2("c_two", 2) == "unsat");
    for (uint32_t depth : {3u, 4u, 6u}) {
        INFO("depth " << depth);
        // Within the assumptions: found, however deep the unrolling is.
        CHECK(smt2("a_not_one", depth) == "sat");
        CHECK(smt2("c_two", depth) == "sat");
        // After the assumptions fail: not reachable.
        CHECK(smt2("a_not_four", depth) == "unsat");
        CHECK(smt2("c_four", depth) == "unsat");
    }
    CHECK(smt2("a_not_four", 6, false) == "sat");
    CHECK(smt2("c_four", 6, false) == "sat");
    // The unbounded format gives the same answers (HORN: "unsat" = violation).
    const auto chc = [&](const char* name) {
        return trim(evalWithZ3(exportSmt(ts, {.format = SmtFormat::Chc, .property = name})));
    };
    CHECK(chc("a_not_one") == "unsat");
    CHECK(chc("c_two") == "unsat");
    CHECK(chc("a_not_four") == "sat");
    CHECK(chc("c_four") == "sat");
}
