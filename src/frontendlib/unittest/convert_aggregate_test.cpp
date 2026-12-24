// SPDX-License-Identifier: MIT
// Unit tests for the conversion of SystemVerilog to the IR: structs, arrays, and nets with several drivers.

#include "convert.hpp"
#include "frontend_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;

TEST_CASE("convert flattens packed/unpacked structs, unpacked arrays, and ports",
          "[convert][aggregate]") {
    const std::string sv = R"(
        typedef struct {
          real V;
          real I;
        } ee_net_t;

        typedef struct packed {
          logic       ok;
          logic [2:0] code;
        } status_t;

        module buf_sub (
            input  ee_net_t in_n,
            output ee_net_t out_n
        );
          assign out_n = '{V: in_n.V, I: in_n.I * 0.5};
        endmodule

        module agg_top (
            input  ee_net_t  src,
            input  real      arr_desc [3:0],
            output ee_net_t  dst,
            output ee_net_t  bus [0:1],
            output status_t  st,
            output real      first_elem
        );
          buf_sub u_buf (.in_n(src), .out_n(dst));
          assign bus[0] = src;
          assign bus[1] = dst;
          assign first_elem = arr_desc[3];
          always_comb begin
            st = '{ok: 1'b1, code: 3'd5};
            if (dst.V < 1.0)
              st.ok = 1'b0;
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("src.V").has_value());
    REQUIRE(ts.find("src.I").has_value());
    REQUIRE(ts.find("dst.V").has_value());
    REQUIRE(ts.find("dst.I").has_value());
    REQUIRE(ts.find("u_buf.in_n.V").has_value());
    REQUIRE(ts.find("u_buf.out_n.I").has_value());
    REQUIRE(ts.find("bus[0].V").has_value());
    REQUIRE(ts.find("bus[1].I").has_value());
    REQUIRE(ts.find("arr_desc[3]").has_value());
    REQUIRE(ts.find("arr_desc[0]").has_value());
    REQUIRE(ts.find("st").has_value());
    CHECK(ts.signals[*ts.find("st")].sort == Sort::bv(4, false));
    CHECK(ts.signals[*ts.find("src.V")].isTopPort);
    CHECK(ts.signals[*ts.find("dst.I")].kind == SignalKind::Wire);
}

TEST_CASE("convert supports aggregate localparam arrays/structs and rejects packed OOB select",
          "[convert][aggregate]") {
    const std::string sv = R"(
        module param_agg_m (
            input  real x [0:3],
            output real weighted,
            output real nom_v
        );
          typedef struct {
            real V;
            real I;
          } ee_net_t;

          localparam real W [0:3] = '{0.1, 0.2, 0.3, 0.4};
          localparam ee_net_t NOM = '{V: 1.8, I: 0.05};

          ee_net_t out_n;
          assign out_n = NOM;
          assign nom_v = out_n.V;

          always_comb begin
            weighted = 0.0;
            for (int i = 0; i < 4; i++)
              weighted += x[i] * W[i];
          end
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("weighted").has_value());
    REQUIRE(ts.find("nom_v").has_value());
    CHECK(ts.signals[*ts.find("weighted")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("nom_v")].kind == SignalKind::Wire);

    const std::string oobSv = R"(
        module packed_oob_m (
            input  logic [3:0] v,
            output logic       b
        );
          always_comb begin
            b = 1'b0;
            for (int i = 0; i < 5; i++)
              b = v[i];
          end
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(oobSv), ConvertError);
}

TEST_CASE("convert resolves multi-driver user-defined nettypes with foreach and .size()",
          "[convert][nettype]") {
    const std::string sv = R"(
        package rnm_udn_pkg;
          typedef struct {
            real V;
            real R;
          } ee_t;

          function automatic real wreal_avg(input real d[]);
            real s = 0.0;
            foreach (d[i])
              s += d[i];
            return s / $itor(d.size());
          endfunction

          function automatic ee_t ee_res(input ee_t d[]);
            real gsum = 0.0;
            real isum = 0.0;
            for (int i = 0; i < d.size(); i++) begin
              if (d[i].R > 0.0) begin
                real g = 1.0 / d[i].R;
                gsum += g;
                isum += d[i].V * g;
              end
            end
            if (gsum > 0.0)
              return '{V: isum / gsum, R: 1.0 / gsum};
            return '{V: 0.0, R: 0.0};
          endfunction

          nettype real wrealavg with wreal_avg;
          nettype ee_t EEnet    with ee_res;
        endpackage

        module leaf_drv import rnm_udn_pkg::*; (
            inout EEnet pin,
            input real  vsrc,
            input real  rsrc,
            output real sensed_v
        );
          assign pin = '{V: vsrc, R: rsrc};
          assign sensed_v = pin.V;
        endmodule

        module mid_wrap import rnm_udn_pkg::*; (
            inout EEnet bus,
            input real  vsrc,
            input real  rsrc,
            output real sensed_v
        );
          leaf_drv u_leaf (.pin(bus), .vsrc(vsrc), .rsrc(rsrc), .sensed_v(sensed_v));
        endmodule

        module udn_top import rnm_udn_pkg::*; (
            input  real v1,
            input  real v2,
            output real avg_out,
            output real ee_v,
            output real ee_r,
            output real leaf_v
        );
          wrealavg vnet;
          assign vnet = v1;
          assign vnet = v2;
          assign avg_out = vnet;

          wrealavg vinit = 1.25;

          EEnet node;
          mid_wrap u_m1 (.bus(node), .vsrc(v1), .rsrc(100.0), .sensed_v(leaf_v));
          assign node = '{V: v2, R: 100.0};
          assign ee_v = node.V;
          assign ee_r = node.R;
        endmodule
    )";

    auto ts = convertInline(sv);
    REQUIRE(ts.find("vnet").has_value());
    REQUIRE(ts.find("vinit").has_value());
    REQUIRE(ts.find("node.V").has_value());
    REQUIRE(ts.find("node.R").has_value());
    REQUIRE(ts.find("u_m1.u_leaf.pin.V").has_value());
    CHECK(ts.signals[*ts.find("vnet")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("vinit")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("node.V")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("u_m1.u_leaf.pin.V")].kind == SignalKind::Wire);
}

TEST_CASE("convert handles wand/wor, fixed foreach, and rejects unresolved multi-driver nets",
          "[convert][nettype][error]") {
    const std::string okSv = R"(
        module wired_and_foreach_m (
            input  logic a,
            input  logic b,
            input  real  arr [3:0],
            output logic y_and,
            output logic y_or,
            output real  sum_r
        );
          wand w_and;
          wor  w_or;
          assign w_and = a;
          assign w_and = b;
          assign w_or  = a;
          assign w_or  = b;
          assign y_and = w_and;
          assign y_or  = w_or;

          always_comb begin
            sum_r = 0.0;
            foreach (arr[k])
              sum_r += arr[k];
          end
        endmodule
    )";
    auto ts = convertInline(okSv);
    REQUIRE(ts.find("w_and").has_value());
    REQUIRE(ts.find("w_or").has_value());
    CHECK(ts.signals[*ts.find("w_and")].kind == SignalKind::Wire);
    CHECK(ts.signals[*ts.find("w_or")].kind == SignalKind::Wire);

    const std::string conflictSv = R"(
        module bad_multi_drv (
            input real a,
            input real b
        );
          nettype real wreal_plain;
          wreal_plain bus;
          assign bus = a;
          assign bus = b;
        endmodule
    )";
    CHECK_THROWS_AS(convertInline(conflictSv), ConvertError);
}
