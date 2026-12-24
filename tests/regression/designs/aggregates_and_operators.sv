// SPDX-License-Identifier: MIT
// Each property compares a construct with its definition written out in basic operators.
module aggregates_and_operators (
    input logic              clk,
    input logic              sel,
    input logic        [3:0] a,
    input logic signed [3:0] b,
    input real               x,
    input real               y
);
  typedef struct {
    real        v;
    logic [3:0] code;
  } sample_t;
  typedef struct {
    sample_t inner;
    logic    ok;
  } outer_t;
  typedef struct packed {
    logic [1:0] hi;
    logic       mid;
    logic [2:0] lo;
  } packed_t;

  sample_t s1, s2, s_mux, s_pat, s_copy;
  outer_t o1, o2, o_mux;
  sample_t bank[1:0];
  sample_t picked;
  real arr1[2:0], arr2[2:0], arr_mux[2:0];
  packed_t pk, pk_named;
  logic [1:0][3:0] pa;
  logic [0:2] up;

  always_comb begin
    s1 = '{v: x, code: a};
    s2 = '{y, 4'd7};
    s_mux = sel ? s1 : s2;
    s_pat = '{default: 0};
    s_copy = s_mux;
    s_copy.code = s_copy.code + 4'd1;
    o1 = '{inner: s1, ok: 1'b1};
    o2 = '{inner: s2, ok: 1'b0};
    o_mux = sel ? o1 : o2;
    bank[0] = o1.inner;
    bank[1] = (sel ? o1 : o2).inner;
    picked = bank[1];
    arr1 = '{x, y, x + y};
    arr2 = '{default: 1.5};
    arr_mux = sel ? arr1 : arr2;
    pk = '{a[1:0], sel, a[3:1]};
    pk_named = '{lo: a[3:1], mid: sel, hi: a[1:0]};
    pa = '{a, 4'd9};
    up = {sel, a[1:0]};
  end

`ifdef FORMAL
  p_struct_mux:   assert property (@(posedge clk) s_mux.v == (sel ? x : y) &&
                                   s_mux.code == (sel ? a : 4'd7));
  p_struct_zero:  assert property (@(posedge clk) s_pat.v == 0.0 && s_pat.code == 4'd0);
  p_struct_copy:  assert property (@(posedge clk) s_copy.v == s_mux.v &&
                                   s_copy.code == 4'(s_mux.code + 4'd1));
  p_nested_mux:   assert property (@(posedge clk) o_mux.inner.v == s_mux.v && o_mux.ok == sel);
  p_bank:         assert property (@(posedge clk) bank[0].v == x && picked.v == s_mux.v &&
                                   picked.code == s_mux.code);
  // `arr[2:0]`: the leftmost pattern element is index 2.
  p_array_order:  assert property (@(posedge clk) arr1[2] == x && arr1[1] == y && arr1[0] == x + y);
  p_array_mux:    assert property (@(posedge clk) arr_mux[0] == (sel ? x + y : 1.5) &&
                                   arr_mux[2] == (sel ? x : 1.5));
  p_packed:       assert property (@(posedge clk) pk == {a[1:0], sel, a[3:1]} && pk == pk_named &&
                                   pk.mid == sel && pk[5:4] == a[1:0]);
  p_packed_array: assert property (@(posedge clk) pa == {a, 4'd9} && pa[1] == a && pa[0][3]);
  p_ascending:    assert property (@(posedge clk) up[0] == sel && up[2] == a[0]);
  p_queries:      assert property (@(posedge clk) $size(arr1) == 3 && $size(pa) == 2);
  p_implies_op:   assert property (@(posedge clk) (sel -> a[0]) == (!sel || a[0]) &&
                                   (sel <-> a[0]) == (sel == a[0]));
  p_implies_real: assert property (@(posedge clk) ((x > 1.0) -> (x > 0.5)));
  p_casts:        assert property (@(posedge clk) $unsigned(b) == 4'(b) &&
                                   $signed(a) == (a[3] ? int'(a) - 16 : int'(a)));
  p_real_bridge:  assert property (@(posedge clk) $itor(b) == (b[3] ? $itor($unsigned(b)) - 16.0
                                                                   : $itor($unsigned(b))));
  p_inside:       assert property (@(posedge clk) (a inside {4'd1, [4'd3 : 4'd5]}) ==
                                   (a == 1 || (a >= 3 && a <= 5)));
  p_inside_real:  assert property (@(posedge clk) (x inside {[0.5 : 1.5]}) ==
                                   (x >= 0.5 && x <= 1.5));
  // Canaries: the same constructs with a wrong expectation.
  p_bad_mux:      assert property (@(posedge clk) s_mux.v == (sel ? y : x));
  p_bad_order:    assert property (@(posedge clk) arr1[0] == x);
  p_bad_packed:   assert property (@(posedge clk) pk[2:0] == a[2:0]);
`endif
endmodule
