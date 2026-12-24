# SPDX-License-Identifier: MIT
# Structs, arrays, assignment patterns, casts, `inside`, `->` and `<->` against their definitions.

source [file join [file dirname [info script]] .. common.tcl]

read [file join $::designs_dir aggregates_and_operators.sv]
expect_elab_ok aggregates_and_operators

foreach p {
    p_struct_mux p_struct_zero p_struct_copy p_nested_mux p_bank p_array_order p_array_mux
    p_packed p_packed_array p_ascending p_queries p_implies_op p_implies_real p_casts
    p_real_bridge p_inside p_inside_real
} {
    expect_proven $p 2
}
foreach p {p_bad_mux p_bad_order p_bad_packed} {
    expect_fail $p 2
}

regression_done
