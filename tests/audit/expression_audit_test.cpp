// SPDX-License-Identifier: MIT
//
// Conversion and encoding of expressions against slang's own constant evaluation.

#include "audit_designs.hpp"
#include "trace_validator.hpp"

#include "bmc.hpp"
#include "convert.hpp"
#include "frontend.hpp"
#include "frontend_test_helpers.hpp"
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

#include <cstdint>
#include <iomanip>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::audit;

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

    const test::TempSvFile tmp(sv.str());
    FrontendOptions fopts;
    fopts.files = {tmp.str()};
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
    const test::TempSvFile tmp("module rand_expr (" + ports.str() + ");\n" + consts.str() + body.str() +
                    assumes.str() + "endmodule\n");
    auto elab = elaborate({.files = {tmp.str()}});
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
