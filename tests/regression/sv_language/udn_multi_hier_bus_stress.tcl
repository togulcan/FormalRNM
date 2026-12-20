# SPDX-License-Identifier: MIT
# Stress regression: 3-level hierarchical `inout EEnet` (Thevenin) multi-driver bus
# with 4 generated drivers, unpacked EEnet rail array, recursive helper inline depth,
# convex-hull proofs, Hi-Z isolation, and dynamic-array resolution.

source [file join [file dirname [info script]] .. common.tcl]

read_sv [file join $::designs_dir udn_multi_hier_bus_stress.sv]
expect_elab_ok udn_multi_hier_bus_stress -top udn_multi_hier_bus_stress

# Verify configurable `max_inline_depth` catches 5-deep recursion at cap=3, succeeds at default=16!
set_max_inline_depth 3
if {![catch {convert} err_msg]} {
    error "expected ConvertError when max_inline_depth=3 for 5-deep rec_popcount"
}
puts "  OK (caught max_inline_depth=3): $err_msg"
set_max_inline_depth 16

# Verify Thevenin IR linearization: zero dead `/ 0.0`, zero nonlinear divisions,
# and exact rational constant folding of fixed rails (`9/5`, `25.0`, `2.0`, `50.0`).
convert
set ir_txt [dump_ir]
if {[string first "/ 0.0" $ir_txt] >= 0} {
    error "unexpected dead division-by-zero survived in UDN IR"
}
if {[string first " / " $ir_txt] >= 0} {
    error "unexpected symbolic real division survived in constant-R UDN IR (should stay QF_LRA)"
}
if {[string first "wire real rails\[0\].V = 9/5" $ir_txt] < 0} {
    error "expected exact rational constant folding of rails[0].V = 9/5"
}

set_jobs 4
expect_proven p_bus_convex_hull 4
expect_proven p_hiz_gives_zero 4
expect_proven p_single_driver_exact 4
expect_proven p_all4_parallel_r25 4
expect_proven p_rail_array_exact 4
expect_proven p_peak_bounded 5
expect_proven p_popcount_le_4 4

expect_fail p_false_bus_cap_1v5 4 bmc
expect_covered c_two_drv_plus_load 4

regression_done
