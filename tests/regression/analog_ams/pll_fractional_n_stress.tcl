# SPDX-License-Identifier: MIT
# Stress regression: Fractional-N PLL with MASH sigma-delta divider, PFD/loop filter,
# VCO, and lock detector — unbounded proofs, covers, VCD trace export, and param sweep.

source [file join [file dirname [info script]] .. common.tcl]

read_sv [file join $::designs_dir pll_fractional_n_stress.sv]
expect_elab_ok pll_fractional_n_stress -top pll_fractional_n_stress

# Unbounded k-Induction proofs across BV <-> Real feedback loop.
set_jobs 4
expect_proven p_vctrl_within_rails 6
expect_proven p_fvco_bounded 6
expect_proven p_lock_cnt_saturated 6
expect_proven p_locked_implies_cnt4 6

# Reachable failure with VCD export check.
set vcd_path [file join [file dirname [info script]] .. .. "pll_frac_n_[pid].vcd"]
file delete -force $vcd_path
set r_fail [prove -engine bmc -depth 8 -property p_false_vctrl_tight_cap -vcd $vcd_path]
if {$r_fail ne "FAIL"} {
    error "expected FAIL for p_false_vctrl_tight_cap, got '$r_fail'"
}
if {![file exists $vcd_path] || [file size $vcd_path] == 0} {
    error "expected non-empty VCD file at $vcd_path"
}
file delete -force $vcd_path
puts "  OK (FAIL + VCD verified): p_false_vctrl_tight_cap"

# Covers (reachable + unreachable).
expect_covered c_mash_carry_fires 6
expect_covered c_pll_locks 8
expect_unreachable c_lock_cnt_5_unreach 8

# Parameter sweep: higher KVCO=1.0, tighter VCTRL_MAX=2.0 still proves rail/VCO bounds.
set_param KVCO 1.0
set_param VCTRL_MAX 2.0
expect_elab_ok pll_fractional_n_stress -top pll_fractional_n_stress
expect_proven p_vctrl_within_rails 5
expect_proven p_fvco_bounded 5

regression_done
