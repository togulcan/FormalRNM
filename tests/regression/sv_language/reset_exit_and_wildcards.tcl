# SPDX-License-Identifier: MIT
# Regression: `$rose` at reset release, wildcard case/inside matching, X as an arbitrary value.

source [file join [file dirname [info script]] .. common.tcl]

frnm::read [file join $::designs_dir reset_exit_and_wildcards.sv]
expect_elab_ok reset_exit_and_wildcards -top reset_exit_and_wildcards

expect_fail p_reset_exit_fail 4
expect_fail p_x_not_zero_fail 2
expect_fail p_x_not_one_fail 2
foreach p {p_after_exit p_casez p_casex p_inside p_real_band p_wild_eq p_wild_ne
           p_inside_expr p_x_known} {
    expect_proven $p 5
}
