# SPDX-License-Identifier: MIT
# Regression: bounded checks of products of signals, which are only quick if the solver keeps the
# fact that a property holds in the cycles before.

source [file join [file dirname [info script]] .. common.tcl]

proc expect_result {how expected} {
    set res [prove {*}$how]
    if {$res ne $expected} {
        error "REGRESSION FAILED: expected $expected with '$how', got '$res'"
    }
    puts "  OK ($expected): $how"
}

# Each property fails or is hit in the cycle that its name gives. The gain is a signal.
expect_verdicts gain_stage {
    module m (input logic clk, input logic en, input real g);
      real v = 1.0;
      always_ff @(posedge clk) v <= v * g;
      always_comb assume (g >= 0.5 && g <= 2.0);
      default clocking @(posedge clk); endclocking
      f0: assert property (v != 1.0);
      f1: assert property (v < 2.0);
      f3: assert property (v < 8.0);
      f5: assert property (v < 32.0);
      f5_en: assert property (disable iff (!en) v < 32.0);
      h6: assert property (v < 32.5);
      c0: cover property (v == 1.0);
      c5: cover property (v == 32.0);
      c6: cover property (v > 32.0);
    endmodule
} {f0 FAIL f1 FAIL f3 FAIL f5 FAIL f5_en FAIL h6 HOLD c0 COVERED c5 COVERED c6 UNREACHABLE}

# Together in one solver, the facts about one property must not hide the failure of another.
clear_property
set all [prove -engine bmc -depth 6 -no_coi]
if {$all ne "FAIL"} { error "REGRESSION FAILED: expected FAIL for all properties, got '$all'" }

# The resource limit counts solver steps, so these results do not depend on the machine. Without
# the facts, both designs need far more.
load_inline square_law {
    module m (input logic clk, input real x);
      real v = 0.0;
      always_ff @(posedge clk) v <= v + 0.1 * (x - v * v);
      always_comb assume (x >= 0.0 && x <= 1.0);
      a: assert property (@(posedge clk) v >= 0.0 && v <= 1.0);
      a_fail: assert property (@(posedge clk) v <= 0.45);
    endmodule
}
expect_result {-engine bmc -depth 10 -property a -rlimit 3000000} PASS
expect_result {-engine bmc -depth 10 -property a -rlimit 3000000 -no_coi} PASS
expect_result {-engine kinduction -depth 10 -property a -rlimit 3000000} PROVEN
expect_result {-engine bmc -depth 5 -property a_fail} PASS
expect_result {-engine bmc -depth 6 -property a_fail} FAIL

load_inline variable_filter {
    module m (input logic clk, input real x, input real k);
      real v = 0.0;
      always_ff @(posedge clk) v <= v + k * (x - v);
      always_comb assume (x >= 0.0 && x <= 1.0 && k >= 0.01 && k <= 0.5);
      a: assert property (@(posedge clk) v >= 0.0 && v <= 1.0);
      a_fail: assert property (@(posedge clk) v <= 0.95);
    endmodule
}
expect_result {-engine bmc -depth 16 -property a -rlimit 3000000} PASS
expect_result {-engine kinduction -depth 16 -property a -rlimit 3000000} PROVEN
expect_result {-engine bmc -depth 5 -property a_fail} PASS
expect_result {-engine bmc -depth 6 -property a_fail} FAIL

regression_done
