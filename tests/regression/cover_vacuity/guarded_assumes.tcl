# SPDX-License-Identifier: MIT
# Regression 16: Path-guarded immediate assumes restricting analog input bounds.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir guarded_assumes.sv]
expect_elab_ok guarded_assumes -top guarded_assumes

expect_hold p_safe_in_regulated_mode 4
expect_fail p_safe_always            4

regression_done
