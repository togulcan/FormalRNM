# SPDX-License-Identifier: MIT
# Regression 40: Hierarchical cover property sweep across parameter V_TH
# and COI ON/OFF consistency.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir buck_cover_and_margins.sv]

# With V_TH=1.10 and v_buck >= 1.0, UV can trip -> cover reachable at cycle 3 (depth 5).
expect_elab_ok buck_cover_and_margins -top buck_cover_and_margins -param V_TH=1.10
set_coi true
expect_covered c_fault_reaches_3 5 bmc
set_coi false
expect_covered c_fault_reaches_3 5 bmc
set_coi true
expect_proven p_fault_cnt_capped 4

# Sweeping V_TH=0.90 below assumed v_buck >= 1.0 makes UV impossible -> UNREACHABLE!
set_param V_TH 0.90
expect_elab_ok buck_cover_and_margins -top buck_cover_and_margins
expect_unreachable c_fault_reaches_3 5 bmc
expect_unreachable c_fault_reaches_3 5 kinduction

regression_done
