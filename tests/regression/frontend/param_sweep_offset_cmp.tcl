# SPDX-License-Identifier: MIT
# Regression 07: Parameter sweep flipping a property from HOLD to FAIL via -param V_OFFSET.

source [file join [file dirname [info script]] .. common.tcl]

# Ideal comparator (V_OFFSET = 0.0 -> threshold 2.50 V): vdd >= 2.51 never trips.
read [file join $::designs_dir offset_comparator.sv]
expect_elab_ok offset_comparator -top offset_comparator -param V_OFFSET=0.0
expect_hold p_safe_above_2v51 4
expect_hold p_safe_above_2v60 4

# Offset comparator (V_OFFSET = 0.02 -> threshold 2.52 V): vdd = 2.515 trips!
set_param V_OFFSET 0.02
expect_elab_ok offset_comparator
expect_fail p_safe_above_2v51 4
expect_hold p_safe_above_2v60 4

regression_done
