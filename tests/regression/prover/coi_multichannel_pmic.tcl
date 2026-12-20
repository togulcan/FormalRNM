# SPDX-License-Identifier: MIT
# Regression 31: 8-channel hierarchical PMIC stressing Cone-of-Influence pruning
# under both BMC and unbounded k-Induction.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir pmic_8channel.sv]
expect_elab_ok pmic_8channel -top pmic_8channel

expect_proven p_ch0_disjoint    4
expect_proven p_ch0_cnt_bounded 4

# Channel 7 reaches fault_cnt == 4 at cycle 4 (holds at depth 4, fails at depth 6)
expect_hold p_ch7_cnt_lt_4 4
expect_fail p_ch7_cnt_lt_4 6 bmc
expect_fail p_ch7_cnt_lt_4 6 kinduction

regression_done
