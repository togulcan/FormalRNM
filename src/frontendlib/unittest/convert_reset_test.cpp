// SPDX-License-Identifier: MIT
// Unit tests for the conversion of SystemVerilog to the IR: resets and initial values.

#include "convert.hpp"
#include "frontend_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;

TEST_CASE("convert never guesses reset by name and supports explicit active-high/low reset and var init",
          "[convert][reset][soundness]") {
    // Regression probe from review §3.1: `first` contains substring "rst", MUST NOT be treated as reset!
    const std::string firstSv = R"(
        module first_probe (
            input  logic       clk,
            input  logic       first,
            input  logic [3:0] d,
            output logic [3:0] q
        );
          always_ff @(posedge clk) begin
            if (first) q <= 4'd5;
            else q <= d;
          end
        endmodule
    )";
    auto tsFirst = convertInline(firstSv);
    auto idQ = tsFirst.find("q");
    REQUIRE(idQ.has_value());
    CHECK(tsFirst.signals[*idQ].kind == SignalKind::State);
    CHECK(tsFirst.signals[*idQ].init == nullptr);

    // Active-high explicit reset only matches `if (rst)`, not `if (!rst)`.
    const std::string activeHighSv = R"(
        module act_hi_m (
            input  logic       clk,
            input  logic       rst,
            input  logic [3:0] d,
            output logic [3:0] q
        );
          always_ff @(posedge clk) begin
            if (rst) q <= 4'd7;
            else q <= d;
          end
        endmodule
    )";
    auto tsWrongPol = convertInline(activeHighSv, {}, {.reset = ResetConfig{"rst", true}});
    CHECK(tsWrongPol.signals[*tsWrongPol.find("q")].init == nullptr);

    auto tsRightPol = convertInline(activeHighSv, {}, {.reset = ResetConfig{"rst", false}});
    REQUIRE(tsRightPol.signals[*tsRightPol.find("q")].init != nullptr);

    // Structural async reset is auto-inferred regardless of signal name (`por_b`, `arst`,
    // reversed `@(negedge por_b or posedge clk)`, or `por_b == 1'b0`), and disabled via
    // `autoAsyncReset = false`.
    const std::string asyncPorSv = R"(
        module async_por_m (
            input  logic       clk,
            input  logic       por_b,
            input  logic [3:0] d,
            output logic [3:0] q
        );
          always_ff @(negedge por_b or posedge clk) begin
            if (por_b == 1'b0) q <= 4'd6;
            else q <= d;
          end
        endmodule
    )";
    auto tsAsyncAuto = convertInline(asyncPorSv);
    REQUIRE(regStorage(tsAsyncAuto, "q").init != nullptr);

    auto tsAsyncDisabled = convertInline(asyncPorSv, {}, {.autoAsyncReset = false});
    CHECK(regStorage(tsAsyncDisabled, "q").kind == SignalKind::State);
    CHECK(regStorage(tsAsyncDisabled, "q").init == nullptr);

    const std::string asyncHiSv = R"(
        module async_hi_m (
            input  logic       clk,
            input  logic       arst,
            input  logic [3:0] d,
            output logic [3:0] q
        );
          always_ff @(posedge clk or posedge arst) begin
            if (arst) q <= 4'd3;
            else q <= d;
          end
        endmodule
    )";
    auto tsAsyncHi = convertInline(asyncHiSv);
    REQUIRE(regStorage(tsAsyncHi, "q").init != nullptr);

    // Invalid reset configuration (missing signal or multi-bit signal) throws ConvertError.
    CHECK_THROWS_AS(convertInline(activeHighSv, {}, {.reset = ResetConfig{"missing_rst", true}}),
                    ConvertError);
    CHECK_THROWS_AS(convertInline(activeHighSv, {}, {.reset = ResetConfig{"d", true}}),
                    ConvertError);

    // Module-level variable declaration initializer populates State::init cleanly.
    const std::string varInitSv = R"(
        module var_init_m (
            input  logic       clk,
            output logic [3:0] cnt
        );
          logic [3:0] r = 4'd9;
          always_ff @(posedge clk)
            r <= r + 4'd1;
          assign cnt = r;
        endmodule
    )";
    auto tsVarInit = convertInline(varInitSv);
    REQUIRE(tsVarInit.find("r").has_value());
    CHECK(tsVarInit.signals[*tsVarInit.find("r")].kind == SignalKind::State);
    CHECK(tsVarInit.signals[*tsVarInit.find("r")].init != nullptr);
    CHECK(tsVarInit.signals[*tsVarInit.find("r")].next != nullptr);
}

TEST_CASE("convert stress: reset condition syntax matrix, polarity mismatches, and conflicting initializers",
          "[convert][reset][stress]") {
    // 1. Active-low condition syntax variants with structural `negedge r`.
    const std::vector<std::string> activeLowConds = {
        "!r", "~r", "r == 1'b0", "1'b0 == r", "r != 1'b1", "1'b1 != r", "!(r == 1'b1)",
    };
    for (const auto& cond : activeLowConds) {
        DYNAMIC_SECTION("active_low_cond=" << cond) {
            std::string sv = "module m (input logic clk, input logic r, input logic [3:0] d, "
                             "output logic [3:0] q); "
                             "always_ff @(posedge clk or negedge r) begin "
                             "if (" + cond + ") q <= 4'd9; else q <= d; end endmodule";
            auto ts = convertInline(sv);
            auto idQ = ts.find("q");
            REQUIRE(idQ.has_value());
            CHECK(ts.signals[*idQ].kind == SignalKind::Wire); // async override
            CHECK(regStorage(ts, "q").init != nullptr);

            // Same syntax must stay unconstrained when autoAsyncReset is disabled.
            auto tsOff = convertInline(sv, {}, {.autoAsyncReset = false});
            CHECK(regStorage(tsOff, "q").init == nullptr);
        }
    }

    // 2. Active-high condition syntax variants with structural `posedge r` (both event orders).
    const std::vector<std::string> activeHighConds = {
        "r", "!(!r)", "r == 1'b1", "1'b1 == r", "r != 1'b0", "1'b0 != r", "!(r == 1'b0)",
    };
    for (const auto& cond : activeHighConds) {
        DYNAMIC_SECTION("active_high_cond=" << cond) {
            std::string sv = "module m (input logic clk, input logic r, input logic [3:0] d, "
                             "output logic [3:0] q); "
                             "always_ff @(posedge r or posedge clk) begin "
                             "if (" + cond + ") q <= 4'd5; else q <= d; end endmodule";
            auto ts = convertInline(sv);
            auto idQ = ts.find("q");
            REQUIRE(idQ.has_value());
            CHECK(ts.signals[*idQ].kind == SignalKind::Wire); // async override
            CHECK(regStorage(ts, "q").init != nullptr);
        }
    }

    // 3. Adversarial mismatched polarity / wrong signal / compound condition MUST NOT infer init.
    const std::vector<std::string> nonResetCases = {
        // negedge r with active-high `if (r)` (polarity mismatch)
        "module m (input logic clk, input logic r, input logic [3:0] d, output logic [3:0] q); "
        "always_ff @(posedge clk or negedge r) begin if (r) q <= 4'd1; else q <= d; end endmodule",
        // posedge r with active-low `if (!r)` (polarity mismatch)
        "module m (input logic clk, input logic r, input logic [3:0] d, output logic [3:0] q); "
        "always_ff @(posedge clk or posedge r) begin if (!r) q <= 4'd1; else q <= d; end endmodule",
        // negedge r with `if (!other)` (signal mismatch)
        "module m (input logic clk, input logic r, input logic other, input logic [3:0] d, "
        "output logic [3:0] q); "
        "always_ff @(posedge clk or negedge r) begin if (!other) q <= 4'd1; else q <= d; end "
        "endmodule",
        // compound condition `if (!r && en)` (not an unconditional reset branch)
        "module m (input logic clk, input logic r, input logic en, input logic [3:0] d, "
        "output logic [3:0] q); "
        "always_ff @(posedge clk or negedge r) begin if (!r && en) q <= 4'd1; else q <= d; end "
        "endmodule",
    };
    for (size_t i = 0; i < nonResetCases.size(); ++i) {
        DYNAMIC_SECTION("adversarial_mismatch_" << i) {
            CHECK_THROWS_AS(convertInline(nonResetCases[i]), ConvertError);
        }
    }

    // 4. Conflicting `initial` block + async reset emits a warning and uses explicit `initial`.
    {
        auto tsConflict = convertInline(R"(
            module conflict_init (input logic clk, input logic rst_n, input logic [3:0] d,
                                  output logic [3:0] q);
              initial q = 4'd1;
              always_ff @(posedge clk or negedge rst_n) begin
                if (!rst_n) q <= 4'd2;
                else q <= d;
              end
            endmodule
        )");
        CHECK_FALSE(tsConflict.warnings.empty());
        auto idQ = tsConflict.find("q");
        REQUIRE(idQ.has_value());
        REQUIRE(regStorage(tsConflict, "q").init != nullptr);
        CHECK(regStorage(tsConflict, "q").init->op == Op::ConstBV);
        CHECK(regStorage(tsConflict, "q").init->bits()[0]); // 4'd1 (explicit initial wins)
        CHECK_FALSE(regStorage(tsConflict, "q").init->bits()[1]);
    }
}

TEST_CASE("convert does not infer synchronous reset initial state from signal names",
          "[convert][reset]") {
    const std::string sv = R"(
        module name_not_reset (
            input  logic       clk,
            input  logic       burst,
            input  logic       first,
            input  logic       worst,
            input  logic       sync_rst,
            output logic [3:0] q_burst,
            output logic [3:0] q_first,
            output logic [3:0] q_worst,
            output logic [3:0] q_sync
        );
          always_ff @(posedge clk) begin
            if (burst) q_burst <= 4'd0;
            else       q_burst <= q_burst + 4'd1;
          end
          always_ff @(posedge clk) begin
            if (first) q_first <= 4'd0;
            else       q_first <= q_first + 4'd1;
          end
          always_ff @(posedge clk) begin
            if (worst) q_worst <= 4'd0;
            else       q_worst <= q_worst + 4'd1;
          end
          always_ff @(posedge clk) begin
            if (sync_rst) q_sync <= 4'd0;
            else          q_sync <= q_sync + 4'd1;
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    for (const char* name : {"q_burst", "q_first", "q_worst", "q_sync"}) {
        auto id = ts.find(name);
        REQUIRE(id.has_value());
        CHECK(ts.signals[*id].kind == SignalKind::State);
        CHECK(ts.signals[*id].init == nullptr);
        CHECK(ts.signals[*id].next != nullptr);
    }
}

TEST_CASE("convert handles initial + always @* order-independently and applies module var initializers",
          "[convert][init]") {
    const std::string initBefore = R"(
        module init_before (input logic a, output logic x);
          initial x = 1'b0;
          always @* x = a;
        endmodule
    )";
    const std::string initAfter = R"(
        module init_after (input logic a, output logic x);
          always @* x = a;
          initial x = 1'b0;
        endmodule
    )";
    auto tsBefore = convertInline(initBefore);
    auto tsAfter = convertInline(initAfter);
    CHECK(tsBefore.signals[*tsBefore.find("x")].kind == SignalKind::Wire);
    CHECK(tsAfter.signals[*tsAfter.find("x")].kind == SignalKind::Wire);
    CHECK_FALSE(tsBefore.warnings.empty());
    CHECK_FALSE(tsAfter.warnings.empty());

    const std::string varInitSv = R"(
        module var_init_m (
            input  logic clk,
            output real  v_reg,
            output real  v_const
        );
          real v_reg_i = 1.25;
          real k_const = 2.5;
          always_ff @(posedge clk) v_reg_i <= v_reg_i + 0.25;
          assign v_reg = v_reg_i;
          assign v_const = k_const;
        endmodule
    )";
    auto tsVar = convertInline(varInitSv);
    auto idReg = tsVar.find("v_reg_i");
    auto idConst = tsVar.find("k_const");
    REQUIRE(idReg.has_value());
    REQUIRE(idConst.has_value());
    CHECK(tsVar.signals[*idReg].kind == SignalKind::State);
    CHECK(tsVar.signals[*idReg].init != nullptr);
    CHECK(tsVar.signals[*idConst].kind == SignalKind::Wire);
    CHECK(tsVar.signals[*idConst].def != nullptr);

    // Unsigned >>> in constant-folded loop bound (`8'h80 >>> 1 == 64`, NOT 192!).
    const std::string constUnsignedAshr = R"(
        module const_ashr_m (output logic [7:0] res);
          always_comb begin
            if ((8'h80 >>> 1) == 8'h40)
              res = 8'hAA;
            else
              res = 8'h55;
          end
        endmodule
    )";
    auto tsAshr = convertInline(constUnsignedAshr);
    auto def = tsAshr.signals[*tsAshr.find("res")].def;
    REQUIRE(def != nullptr);
    CHECK(def->op == Op::ConstBV);
    // 8'hAA = 0b10101010 -> LSB is 0, MSB is 1.
    REQUIRE(def->bits().size() == 8);
    CHECK(def->bits()[0] == false);
    CHECK(def->bits()[1] == true);
    CHECK(def->bits()[7] == true);
}
