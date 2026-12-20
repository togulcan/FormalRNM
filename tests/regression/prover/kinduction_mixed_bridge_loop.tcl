# SPDX-License-Identifier: MIT
# Regression 33: Closed-loop mixed-signal AGC proving unbounded safety across
# the digital-to-analog $itor() bridge via k-Induction.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir digital_agc_loop.sv]
expect_elab_ok digital_agc_loop -top digital_agc_loop

expect_proven p_gain_clamped      5
expect_proven p_vout_clamped      5
expect_hold   p_overtight_vout_cap 3
expect_fail   p_overtight_vout_cap 5 kinduction

regression_done
