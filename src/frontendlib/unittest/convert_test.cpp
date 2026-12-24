// SPDX-License-Identifier: MIT
// Unit tests for the conversion of SystemVerilog to the IR: basic constructs.

#include "convert.hpp"
#include "frontend_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <string>
#include <utility>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;

TEST_CASE("convert maps top-level ports and sorts accurately", "[convert]") {
    const std::string sv = R"(
        module ports_m (
            input  logic              clk,
            input  logic [7:0]        u8_in,
            input  logic signed [7:0] s8_in,
            input  real               vin,
            output real               vout,
            output logic              flag
        );
          assign vout = vin + 1.0;
          assign flag = (u8_in == 8'd0) && (s8_in < 0);
        endmodule
    )";

    auto ts = convertInline(sv);
    CHECK(ts.top == "ports_m");

    auto idU8 = ts.find("u8_in");
    auto idS8 = ts.find("s8_in");
    auto idVin = ts.find("vin");
    auto idVout = ts.find("vout");
    auto idFlag = ts.find("flag");

    REQUIRE(idU8.has_value());
    REQUIRE(idS8.has_value());
    REQUIRE(idVin.has_value());
    REQUIRE(idVout.has_value());
    REQUIRE(idFlag.has_value());

    CHECK(ts.signals[*idU8].kind == SignalKind::Input);
    CHECK(ts.signals[*idU8].sort == Sort::bv(8, false));
    CHECK(ts.signals[*idU8].isTopPort);

    CHECK(ts.signals[*idS8].kind == SignalKind::Input);
    CHECK(ts.signals[*idS8].sort == Sort::bv(8, true));

    CHECK(ts.signals[*idVin].kind == SignalKind::Input);
    CHECK(ts.signals[*idVin].sort.isReal());

    CHECK(ts.signals[*idVout].kind == SignalKind::Wire);
    CHECK(ts.signals[*idVout].sort.isReal());
    CHECK(ts.signals[*idVout].def != nullptr);

    CHECK(ts.signals[*idFlag].kind == SignalKind::Wire);
    CHECK(ts.signals[*idFlag].sort == Sort::boolean());
    CHECK(ts.signals[*idFlag].def != nullptr);
}

TEST_CASE("convert handles always_comb with if/else, case, and blocking SSA", "[convert]") {
    const std::string sv = R"(
        module comb_m (
            input  logic [1:0] sel,
            input  real        a,
            input  real        b,
            output real        y
        );
          real tmp;
          always_comb begin
            tmp = a;
            case (sel)
              2'd0: tmp = a + b;
              2'd1: tmp = a - b;
              2'd2: tmp = tmp * 2.0;
              default: tmp = 0.0;
            endcase
            if (sel == 2'd3)
              y = -a;
            else
              y = tmp;
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    auto idY = ts.find("y");
    REQUIRE(idY.has_value());
    CHECK(ts.signals[*idY].kind == SignalKind::Wire);
    CHECK(ts.signals[*idY].sort.isReal());
    CHECK(ts.signals[*idY].def != nullptr);
}

TEST_CASE("convert handles always_ff state registers with reset and hold", "[convert]") {
    const std::string sv = R"(
        module seq_m (
            input  logic       clk,
            input  logic       rst_n,
            input  logic       en,
            input  real        din,
            output logic [3:0] cnt,
            output real        v_hold
        );
          always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) begin
              cnt    <= 4'd3;
              v_hold <= 1.25;
            end else if (en) begin
              cnt    <= cnt + 4'd1;
              v_hold <= din;
            end
          end
        endmodule
    )";

    // With autoAsyncReset disabled, registers start unconstrained (init == nullptr).
    auto tsNoRst = convertInline(sv, {}, {.autoAsyncReset = false});
    CHECK(regStorage(tsNoRst, "cnt").kind == SignalKind::State);
    CHECK(regStorage(tsNoRst, "cnt").init == nullptr);
    CHECK(regStorage(tsNoRst, "cnt").next != nullptr);
    CHECK(regStorage(tsNoRst, "v_hold").kind == SignalKind::State);
    CHECK(regStorage(tsNoRst, "v_hold").init == nullptr);
    CHECK(regStorage(tsNoRst, "v_hold").next != nullptr);

    // By default, structural async reset `@(posedge clk or negedge rst_n)` populates State::init.
    auto ts = convertInline(sv);

    CHECK(regStorage(ts, "cnt").kind == SignalKind::State);
    CHECK(regStorage(ts, "cnt").sort == Sort::bv(4));
    CHECK(regStorage(ts, "cnt").init != nullptr);
    CHECK(regStorage(ts, "cnt").next != nullptr);

    CHECK(regStorage(ts, "v_hold").kind == SignalKind::State);
    CHECK(regStorage(ts, "v_hold").sort.isReal());
    CHECK(regStorage(ts, "v_hold").init != nullptr);
    CHECK(regStorage(ts, "v_hold").next != nullptr);
}

TEST_CASE("convert handles bit-selects, part-selects, concat, and replication", "[convert]") {
    const std::string sv = R"(
        module bits_m (
            input  logic [7:0] x,
            output logic [7:0] swapped,
            output logic [3:0] rep,
            output logic       msb
        );
          assign swapped = {x[3:0], x[7:4]};
          assign rep     = {2{x[1:0]}};
          assign msb     = x[7];
        endmodule
    )";

    auto ts = convertInline(sv);
    for (const char* name : {"swapped", "rep", "msb"}) {
        auto id = ts.find(name);
        REQUIRE(id.has_value());
        CHECK(ts.signals[*id].kind == SignalKind::Wire);
        CHECK(ts.signals[*id].def != nullptr);
    }
}

TEST_CASE("convert handles mixed-signal domain bridges ($itor and $rtoi)", "[convert]") {
    const std::string sv = R"(
        module bridge_m (
            input  logic [3:0] code,
            input  real        vin,
            output real        vout,
            output logic [7:0] quant
        );
          always_comb begin
            vout  = $itor(code) * 0.25;
            quant = 8'($rtoi(vin * 10.0));
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    auto idVout = ts.find("vout");
    auto idQuant = ts.find("quant");
    REQUIRE(idVout.has_value());
    REQUIRE(idQuant.has_value());
    CHECK(ts.signals[*idVout].sort.isReal());
    CHECK(ts.signals[*idQuant].sort == Sort::bv(8));
}

TEST_CASE("convert extracts immediate assume/assert with path conditions", "[convert]") {
    const std::string sv = R"(
        module imm_props (
            input logic en,
            input real  vin
        );
          always_comb begin
            assume (vin >= 0.0);
            if (en) begin
              assume (vin <= 3.3);
              assert (vin >= 0.0);
            end
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    CHECK(ts.assumes().size() == 2);
    CHECK(ts.asserts().size() == 1);
    // The guarded assert must carry an enable condition that is not trivially constant true.
    CHECK(ts.asserts()[0]->enable != nullptr);
    CHECK_FALSE(ts.asserts()[0]->enable->constBool().value_or(false));
}

TEST_CASE("convert flattens module hierarchy and parameterized instances", "[convert]") {
    auto res = elaborate({.files = {FORMALRNM_EXAMPLES_DIR "/hierarchical_pmic.sv"}});
    REQUIRE(res.ok());

    auto ts = convert(*res.design);
    CHECK(ts.top == "hierarchical_pmic");
    CHECK(ts.find("vcore").has_value());
    CHECK(ts.find("vio").has_value());
    CHECK(ts.find("alert").has_value());
    CHECK(findProperty(ts, "p_both_ok_clears_alert") != nullptr);
    CHECK(findProperty(ts, "p_vcore_never_trips_above_0v8") != nullptr);
}

TEST_CASE("convert handles generate-if and generate-for blocks", "[convert]") {
    const std::string sv = R"(
        module gen_m #(parameter bit USE_OFFSET = 1) (
            input  real vin,
            output real vout
        );
          generate
            if (USE_OFFSET) begin : g_off
              assign vout = vin + 0.1;
            end else begin : g_no_off
              assign vout = vin;
            end
          endgenerate
        endmodule
    )";

    auto ts = convertInline(sv);
    auto idVout = ts.find("vout");
    REQUIRE(idVout.has_value());
    CHECK(ts.signals[*idVout].def != nullptr);
}

TEST_CASE("convert throws ConvertError on unsupported constructs", "[convert]") {
    const std::string sv = R"(
        module unsup_m (
            input  logic       clk,
            input  logic [3:0] n,
            output logic [3:0] acc
        );
          always_comb begin
            int i = 0;
            acc = 4'd0;
            while (i < n) begin
              acc = acc + 4'd1;
              i = i + 1;
            end
          end
        endmodule
    )";

    auto design = elaborateInline(sv);
    CHECK_THROWS_AS(convert(*design), ConvertError);
}

TEST_CASE("convert handles compound assignments, always @*, initial, and enums", "[convert]") {
    const std::string sv = R"(
        module misc_sv_m (
            input  logic       clk,
            input  logic       step,
            output logic [3:0] cnt,
            output logic       is_done,
            output real        acc
        );
          typedef enum logic [1:0] { IDLE = 2'd0, RUN = 2'd1, DONE = 2'd2 } state_t;
          state_t st;

          initial begin
            st  = IDLE;
            cnt = 4'd0;
            acc = 0.5;
          end

          always @* begin
            is_done = (st == DONE);
          end

          always_ff @(posedge clk) begin
            if (step) begin
              logic [3:0] next_cnt = cnt;
              real        next_acc = acc;
              next_cnt += 4'd1;
              next_acc -= 0.1;
              cnt <= next_cnt;
              acc <= next_acc;
              if (cnt == 4'd3)
                st <= DONE;
              else
                st <= RUN;
            end
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    auto idCnt = ts.find("cnt");
    auto idAcc = ts.find("acc");
    auto idDone = ts.find("is_done");
    REQUIRE(idCnt.has_value());
    REQUIRE(idAcc.has_value());
    REQUIRE(idDone.has_value());

    CHECK(ts.signals[*idCnt].kind == SignalKind::State);
    CHECK(ts.signals[*idCnt].init != nullptr);
    CHECK(ts.signals[*idCnt].next != nullptr);
    CHECK(ts.signals[*idAcc].kind == SignalKind::State);
    CHECK(ts.signals[*idAcc].sort.isReal());
    CHECK(ts.signals[*idAcc].init != nullptr);
    CHECK(ts.signals[*idAcc].next != nullptr);
    CHECK(ts.signals[*idDone].kind == SignalKind::Wire);
}

TEST_CASE("convert preserves blocking assignments in clocked blocks as State next-state",
          "[convert][blocking]") {
    const std::string sv = R"(
        module blocking_seq (
            input  logic clk,
            input  logic rst_n,
            input  real  vin,
            output real  vout
        );
          always @(posedge clk or negedge rst_n) begin
            if (!rst_n) begin
              vout = 0.25;
            end else begin
              real tmp;
              tmp = vin + 1.0;
              vout = tmp * 2.0;
            end
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    auto idVout = ts.find("vout");
    REQUIRE(idVout.has_value());
    const Signal flop = regStorage(ts, "vout");
    CHECK(flop.kind == SignalKind::State);
    CHECK(flop.init != nullptr);
    CHECK(flop.next != nullptr);
    CHECK_FALSE(ts.find("tmp").has_value());
}

TEST_CASE("convert models X/Z literals as arbitrary inputs", "[convert][xstate]") {
    // Fully unknown literals (from any syntax) become a fresh input plus one warning per site.
    for (const char* rhs : {"'x", "'z", "8'bx", "8'hzz"}) {
        INFO(rhs);
        auto ts = convertInline(std::string("module m (output logic [7:0] y); assign y = ") + rhs +
                                "; endmodule");
        const auto x = ts.find("__x_0");
        REQUIRE(x.has_value());
        CHECK(ts.signals[*x].kind == SignalKind::Input);
        CHECK(ts.signals[*x].sort.width == 8);
        REQUIRE(ts.warnings.size() == 1);
        CHECK(ts.warnings[0].find("arbitrary value") != std::string::npos);
    }

    // Two literals are independent unknowns.
    auto two = convertInline("module m (output logic a, output logic b); assign a = 'x; "
                             "assign b = 'x; endmodule");
    CHECK(two.find("__x_1").has_value());

    auto param = convertInline("module m (output logic [3:0] y); "
                               "localparam logic [3:0] P = 4'b10x1; assign y = P; endmodule");
    CHECK(param.find("__x_0").has_value());

    // Operators that observe X cannot be modelled in 2-state logic.
    using Catch::Matchers::ContainsSubstring;
    CHECK_THROWS_WITH(convertInline("module m (input logic [3:0] a, output logic y); "
                                    "assign y = (a === 4'b1xxx); endmodule"),
                      ContainsSubstring("X/Z"));
    CHECK_THROWS_WITH(convertInline("module m (input logic a, output logic y); "
                                    "assign y = (a !== 1'bz); endmodule"),
                      ContainsSubstring("X/Z"));
}

TEST_CASE("convert marks the global clock unless the design reads it as data",
          "[convert][clock]") {
    auto edgeOf = [](const TransitionSystem& ts, const std::string& name) {
        return ts.signals.at(ts.find(name).value()).clockEdge;
    };
    auto clockWarnings = [](const TransitionSystem& ts) {
        std::vector<std::string> out;
        for (const auto& w : ts.warnings) {
            if (w.find("is read as data") != std::string::npos)
                out.push_back(w);
        }
        return out;
    };
    // `extra` is placed in a design with a clocked child behind a pass-through port.
    auto design = [](const std::string& extra, const std::string& edge = "posedge") {
        return "module child (input logic ck, input logic d, output logic q);\n"
               "  always_ff @(" + edge + " ck) q <= d;\nendmodule\n"
               "module m (input logic clk, input logic en, output logic q, output logic g);\n"
               "  child u (.ck(clk), .d(en), .q(q));\n" + extra + "\nendmodule\n";
    };

    SECTION("a clock that is only used for its edge is marked, with its aliases") {
        auto ts = convertInline(design("assign g = en; p: assert property (@(posedge clk) q |=> 1);"));
        CHECK(edgeOf(ts, "clk") == ClockEdge::Pos);
        CHECK(edgeOf(ts, "u.ck") == ClockEdge::Pos);
        CHECK(edgeOf(ts, "en") == ClockEdge::None);
        CHECK(edgeOf(ts, "q") == ClockEdge::None);
        CHECK(clockWarnings(ts).empty());

        auto neg = convertInline(design("assign g = en;", "negedge"));
        CHECK(edgeOf(neg, "clk") == ClockEdge::Neg);
        CHECK(edgeOf(neg, "u.ck") == ClockEdge::Neg);
    }
    SECTION("a clock that is read as data keeps its value and is reported") {
        const std::pair<std::string, std::string> cases[] = {
            {"assign g = clk & en;", "'g'"},
            {"assign g = u.ck & en;", "'g'"},
            {"always_ff @(posedge clk) g <= ~clk;", "'g'"},
            {"p_lvl: assert property (@(posedge clk) !clk);", "'p_lvl' at "},
            {"p_past: assert property (@(posedge clk) en |=> $past(clk));", "an assertion;"},
        };
        for (const auto& [extra, reader] : cases) {
            INFO(extra);
            auto ts = convertInline(design(extra));
            CHECK(edgeOf(ts, "clk") == ClockEdge::None);
            CHECK(edgeOf(ts, "u.ck") == ClockEdge::None);
            auto warnings = clockWarnings(ts);
            REQUIRE(warnings.size() == 1);
            INFO(warnings[0]);
            CHECK(warnings[0].find("read as data by " + reader) != std::string::npos);
        }
    }
    SECTION("multi-clock mode has no global clock") {
        auto ts = convertInline(design("assign g = clk & en;"), {}, {.multiClock = true});
        CHECK(edgeOf(ts, "clk") == ClockEdge::None);
        CHECK(clockWarnings(ts).empty());
    }
}

TEST_CASE("Conversion for a replay keeps real operations as written", "[convert]") {
    const auto design = test::elaborateInline(R"(
        module m(input real a, output real quotient, product, folded);
          assign quotient = a / 10.0;
          assign product = a * 0.1 * 3.0;
          assign folded = 0.1 + 0.2;
        endmodule)");
    AstConverter converter(*design);
    const auto def = [](const ir::TransitionSystem& ts, const char* name) {
        return ts.signals[ts.find(name).value()].def;
    };

    const auto exact = converter.convert();
    CHECK_FALSE(exact.floatingPoint);
    CHECK(def(exact, "quotient")->op == ir::Op::Mul); // by exactly 1/10
    CHECK(def(exact, "product")->args[0]->op == ir::Op::Var);
    CHECK(def(exact, "folded")->text() == "3/10");

    const auto rounded = converter.convertForReplay();
    CHECK(rounded.floatingPoint);
    CHECK(def(rounded, "quotient")->op == ir::Op::Div);
    CHECK(def(rounded, "product")->args[0]->op == ir::Op::Mul);
    CHECK(def(rounded, "folded")->text() == "0.30000000000000004");
}
