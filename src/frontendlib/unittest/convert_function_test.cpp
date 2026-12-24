// SPDX-License-Identifier: MIT
// Unit tests for the conversion of SystemVerilog to the IR: functions, loops, and constant evaluation.

#include "convert.hpp"
#include "frontend_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;

TEST_CASE("convert unrolls static for loops, inc/dec, and repeat loops", "[convert][loops]") {
    const std::string sv = R"(
        module loops_m (
            input  logic [3:0] in_bits,
            input  real        ch [0:3],
            output logic [3:0] rev_bits,
            output real        sum_out,
            output logic [3:0] rep_cnt
        );
          always_comb begin
            sum_out = 0.0;
            for (int i = 0; i < 4; i++) begin
              sum_out += ch[i];
            end
            for (int j = 3; j >= 0; j--) begin
              rev_bits[j] = in_bits[3 - j];
            end
            rep_cnt = 4'd0;
            repeat (3) begin
              rep_cnt++;
            end
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("ch[0]").has_value());
    REQUIRE(ts.find("ch[3]").has_value());
    REQUIRE(ts.find("sum_out").has_value());
    REQUIRE(ts.find("rev_bits").has_value());
    REQUIRE(ts.find("rep_cnt").has_value());
    // Loop variables must not leak into transition system signals.
    CHECK_FALSE(ts.find("i").has_value());
    CHECK_FALSE(ts.find("j").has_value());
}

TEST_CASE("convert rejects non-constant and oversized for loops", "[convert][loops][error]") {
    const std::string nonConstSv = R"(
        module bad_loop_dyn (
            input  logic [3:0] n,
            output logic [3:0] acc
        );
          always_comb begin
            acc = 4'd0;
            for (int i = 0; i < n; i++)
              acc += 4'd1;
          end
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(nonConstSv), ConvertError);

    const std::string hugeSv = R"(
        module bad_loop_huge (
            output int acc
        );
          always_comb begin
            acc = 0;
            for (int i = 0; i < 300; i++)
              acc += 1;
          end
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(hugeSv), ConvertError);
}

TEST_CASE("convert inlines user-defined functions with early return and structs",
          "[convert][func]") {
    const std::string sv = R"(
        module func_m (
            input  real x,
            input  real lo,
            input  real hi,
            output real clamped,
            output real abs_x,
            output real scaled_v,
            output real scaled_i
        );
          typedef struct {
            real V;
            real I;
          } ee_net_t;

          function automatic real abs_real(input real a);
            if (a < 0.0)
              return -a;
            return a;
          endfunction

          function automatic real clamp_real(input real v, input real mn, input real mx);
            if (v < mn)
              clamp_real = mn;
            else if (v > mx)
              clamp_real = mx;
            else
              clamp_real = v;
          endfunction

          function automatic ee_net_t scale_net(input ee_net_t n, input real k);
            ee_net_t r;
            r.V = n.V * k;
            r.I = n.I * k;
            return r;
          endfunction

          ee_net_t out_net;
          assign clamped = clamp_real(x, lo, hi);
          assign abs_x   = abs_real(x);
          assign out_net = scale_net('{V: x, I: 0.5}, 2.0);
          assign scaled_v = out_net.V;
          assign scaled_i = out_net.I;
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("clamped").has_value());
    REQUIRE(ts.find("abs_x").has_value());
    REQUIRE(ts.find("out_net.V").has_value());
    REQUIRE(ts.find("out_net.I").has_value());
    REQUIRE(ts.find("scaled_v").has_value());
    REQUIRE(ts.find("scaled_i").has_value());
    CHECK(ts.signals[*ts.find("out_net.V")].sort.isReal());
    CHECK(ts.signals[*ts.find("out_net.I")].sort.isReal());
}

TEST_CASE("convert rejects recursive user-defined function exceeding depth limit",
          "[convert][func][error]") {
    const std::string sv = R"(
        module bad_rec_m (
            input  int x,
            output int y
        );
          function automatic int inf_rec(input int n);
            return inf_rec(n + 1);
          endfunction
          assign y = inf_rec(x);
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(sv), ConvertError);
}

TEST_CASE("convert handles symbolic early return inside for loop in user function",
          "[convert][func][loops]") {
    const std::string sv = R"(
        module fn_loop_ret_m (
            input  real ch [0:3],
            output int  first_hi
        );
          function automatic int find_first(input real a [0:3]);
            for (int i = 0; i < 4; i++) begin
              if (a[i] > 2.0)
                return i;
            end
            return -1;
          endfunction

          assign first_hi = find_first(ch);
        endmodule
    )";

    auto ts = convertInline(sv);
    auto id = ts.find("first_hi");
    REQUIRE(id.has_value());
    CHECK(ts.signals[*id].kind == SignalKind::Wire);
    CHECK(ts.signals[*id].def != nullptr);
}

TEST_CASE("convert short-circuits constant if, ternary, and &&/||/-> in loops and recursion",
          "[convert][loops][func]") {
    const std::string sv = R"(
        module short_circuit_m (
            input  real  ch [0:3],
            input  real  v,
            output real  diff_sum,
            output real  scaled_v,
            output int   fact4,
            output logic flag
        );
          function automatic int fact(input int n);
            if (n <= 1) return 1;
            else return n * fact(n - 1);
          endfunction

          function automatic real scale_pow2(input real x, input int k);
            return (k <= 0) ? x : scale_pow2(x + x, k - 1);
          endfunction

          real prev;
          always_comb begin
            diff_sum = 0.0;
            flag     = 1'b0;
            prev     = 0.0;
            for (int i = 0; i < 4; i++) begin
              prev = (i > 0) ? ch[i - 1] : 0.0;
              if (i > 0)
                diff_sum += ch[i] - ch[i - 1];
              else
                diff_sum += prev;
              if (i > 0 && ch[i - 1] > 1.0)
                flag = 1'b1;
              if (i == 0 || ch[i - 1] < 0.0)
                flag = flag;
            end
            scaled_v = scale_pow2(v, 3);
            fact4    = fact(4);
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("diff_sum").has_value());
    REQUIRE(ts.find("scaled_v").has_value());
    REQUIRE(ts.find("fact4").has_value());
    CHECK(ts.signals[*ts.find("diff_sum")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("scaled_v")].kind == SignalKind::Wire);

    // Unbounded symbolic recursion must still hit the inline depth cap and throw ConvertError.
    const std::string unboundedRec = R"(
        module unbounded_rec_m (
            input  int n,
            output int y
        );
          function automatic int bad_fact(input int k);
            if (k <= 1) return 1;
            else return k * bad_fact(k - 1);
          endfunction
          assign y = bad_fact(n);
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(unboundedRec), ConvertError);
}

TEST_CASE("convert handles complex const-eval loop ops, zero repeat, and uwire conflicts",
          "[convert][loops][nettype][error]") {
    const std::string sv = R"(
        module const_ops_m (
            input  real  arr [0:7],
            output real  acc,
            output logic rpt_untouched
        );
          int idx, s, m;
          always_comb begin
            acc = 0.0;
            idx = 0;
            s   = 0;
            m   = 0;
            // Exercises /, %, &, |, ^, <<, >>, >>>, ~, unary -, ternary, extract, concat.
            for (int i = 0; i < 4; i++) begin
              idx = (((i * 3) / 2) % 4) | ((1 << 2) & 4);
              s   = ((idx ^ 0) >> 0) + ((32'sd8 >>> 2) - 2);
              m   = (s >= 0) ? (s & 7) : 0;
              acc += arr[m];
            end
            rpt_untouched = 1'b1;
            repeat (0)
              rpt_untouched = 1'b0;
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("acc").has_value());
    REQUIRE(ts.find("rpt_untouched").has_value());
    auto rptDef = ts.signals[*ts.find("rpt_untouched")].def;
    REQUIRE(rptDef != nullptr);
    REQUIRE(rptDef->constBool().has_value());
    CHECK(*rptDef->constBool() == true);

    const std::string multiWire = R"(
        module multi_wire_err (
            input logic a,
            input logic b,
            output logic y
        );
          wire w;
          assign w = a;
          assign w = b;
          assign y = w;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(multiWire), ConvertError);

    const std::string multiUwire = R"(
        module multi_uwire_err (
            input logic a,
            input logic b,
            output logic y
        );
          uwire uw;
          assign uw = a;
          assign uw = b;
          assign y = uw;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(multiUwire), ConvertError);
}

TEST_CASE("convert simplifies slang 32-bit literal width noise and honors configurable loop/inline limits",
          "[convert][simplify]") {
    // 1. `cnt <= cnt + 1` should simplify cleanly to 4-bit Add without zext<32> noise.
    auto tsCnt = convertInline(R"(
        module clean_cnt (input logic clk, input logic rst_n, output logic [3:0] cnt);
          always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) cnt <= 4'd0;
            else cnt <= cnt + 1;
          end
        endmodule
    )",
                               {}, {.reset = ResetConfig{"rst_n", true}});
    std::string dumped = ir::dump(tsCnt);
    CHECK(dumped.find("zext<32>") == std::string::npos);

    // 2. Configurable maxLoopIterations: 10-iteration loop fails at cap=8, succeeds at cap=12.
    const std::string loopSv = R"(
        module loop_cap_m (input logic [7:0] x, output logic [7:0] y);
          always_comb begin
            y = 8'd0;
            for (int i = 0; i < 10; i++)
              y = y + x;
          end
        endmodule
    )";
    try {
        (void)convertInline(loopSv, {}, {.maxLoopIterations = 8});
        FAIL("expected ConvertError for loop exceeding maxLoopIterations=8");
    } catch (const ConvertError& err) {
        CHECK(std::string(err.what()).find("8 iterations") != std::string::npos);
    }
    auto tsLoopOk = convertInline(loopSv, {}, {.maxLoopIterations = 12});
    CHECK(tsLoopOk.find("y").has_value());

    // 3. Configurable maxInlineDepth: 4-deep recursion fails at cap=3, succeeds at cap=6.
    const std::string recSv = R"(
        module rec_cap_m (input logic [7:0] x, output logic [7:0] y);
          function automatic logic [7:0] add_n(input int n, input logic [7:0] v);
            if (n <= 0) return v;
            else return add_n(n - 1, v + 8'd1);
          endfunction
          assign y = add_n(4, x);
        endmodule
    )";
    try {
        (void)convertInline(recSv, {}, {.maxInlineDepth = 3});
        FAIL("expected ConvertError for recursion exceeding maxInlineDepth=3");
    } catch (const ConvertError& err) {
        CHECK(std::string(err.what()).find("(3;") != std::string::npos);
    }
    auto tsRecOk = convertInline(recSv, {}, {.maxInlineDepth = 6});
    CHECK(tsRecOk.find("y").has_value());
}

TEST_CASE("constant evaluation of a value that is used twice per iteration stays linear",
          "[convert][loop]") {
    // Evaluated without sharing, 60 doublings would take 2^60 steps.
    const auto ts = convertInline(R"(
        module m (input logic clk);
          logic [31:0] y;
          always_comb begin
            automatic logic [31:0] x = 1;
            for (int i = 0; i < 60; i++) x = x + x;
            if (x == 0) y = 1; else y = 2;
          end
          assert property (@(posedge clk) y == 1);
        endmodule
    )");
    CHECK(ts.properties.size() == 1);
}
