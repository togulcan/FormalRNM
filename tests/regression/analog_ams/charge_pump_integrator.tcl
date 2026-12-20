# SPDX-License-Identifier: MIT
# Regression 17: PLL charge-pump integrator with rail clamping and exact ramp depth.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir pll_charge_pump.sv]
expect_elab_ok pll_charge_pump -top pll_charge_pump

expect_hold p_clamped_rails  8
expect_hold p_balanced_holds 8

# Starts at 0.0, max +0.10/cycle -> max at cycle 4 is 0.40 < 0.50 (HOLD at depth 5),
# reaches 0.50 at cycle 5 (FAIL at depth 6).
expect_hold p_below_0v50     5
expect_fail p_below_0v50     6

regression_done
