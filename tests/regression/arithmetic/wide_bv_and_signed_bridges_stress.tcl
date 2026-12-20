# SPDX-License-Identifier: MIT
# Stress regression: 80-bit & 128-bit wide BV arithmetic/shifts, signed & unsigned
# $itor/$rtoi/rounding-half-away-from-zero bridges, modulo wraparound, and IR width-noise check.

source [file join [file dirname [info script]] .. common.tcl]

read_sv [file join $::designs_dir wide_bv_and_signed_bridges_stress.sv]
expect_elab_ok wide_bv_and_signed_bridges_stress -top wide_bv_and_signed_bridges_stress

# Verify IR simplification eliminated slang's 32-bit zext noise on `small_cnt <= small_cnt + 1`
# and narrowed 32-bit `$rtoi(vin)` directly to 8-bit `$rtoi<8>(vin)`.
set ir_txt [dump_ir]
if {[string first "zext<32>(small_cnt)" $ir_txt] >= 0} {
    error "expected IrSimplifier to eliminate zext<32>(small_cnt) width noise"
}
if {[string first "\$rtoi<8>(vin)" $ir_txt] < 0} {
    error "expected IrSimplifier to narrow 32-bit \$rtoi(vin) to \$rtoi<8>(vin)"
}
puts "  OK (IR clean: no zext<32>(small_cnt), narrowed \$rtoi<8>(vin))"

set_jobs 4
expect_proven p_acc128_lanes_equal 6
expect_proven p_ashr80_preserves_neg_sign 3
expect_proven p_lshr80_mask_zero_mid 3
expect_proven p_neg_half_trunc_vs_round 3
expect_proven p_pos_half_trunc_vs_round 3
expect_proven p_wrap_u4_16p5 3
expect_proven p_wrap_u4_neg1p5 3
expect_proven p_trunc_round_diff_le_1 3

expect_fail p_false_rtoi_is_floor 3 bmc
expect_covered c_acc128_reaches_4 6

regression_done
