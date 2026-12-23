# SPDX-License-Identifier: MIT
# Regression: End-to-end Tcl SMT-LIB2, VMT, and CHC-SMT2 export across mixed-signal,
# pure-BV, $rtoi domain-bridge, cover, and EEnet UDN benchmarks.

source [file join [file dirname [info script]] .. common.tcl]

proc assert_contains {haystack needle ctx} {
    if {[string first $needle $haystack] < 0} {
        error "REGRESSION FAILED ($ctx): expected substring '$needle' in output"
    }
}

proc assert_not_contains {haystack needle ctx} {
    if {[string first $needle $haystack] >= 0} {
        error "REGRESSION FAILED ($ctx): unexpected substring '$needle' in output"
    }
}

proc read_file_text {path} {
    set ch [open $path r]
    set data [read $ch]
    close $ch
    return $data
}

# 1. Mixed BV + Real benchmark (`uvlo_monitor.sv`): smt2, vmt, chc + file round-trip
frnm::read [file join $::examples_dir uvlo_monitor.sv]
expect_elab_ok uvlo_monitor -top uvlo_monitor

set smt_uvlo [export_smt2 -depth 5 -property p_no_glitch_reset]
assert_contains $smt_uvlo "(set-logic ALL)" "uvlo smt2 logic"
assert_contains $smt_uvlo "(declare-fun vdd@0 () Real)" "uvlo smt2 decl"
assert_contains $smt_uvlo "(declare-fun vdd@4 () Real)" "uvlo smt2 depth"
assert_not_contains $smt_uvlo "vdd@5" "uvlo smt2 upper bound"
assert_contains $smt_uvlo "(check-sat)" "uvlo smt2 check-sat"
assert_not_contains $smt_uvlo "(get-model)" "uvlo smt2 no get-model by default"

set smt_model [::frnm::export_smt2 -depth 3 -property p_reset_when_low -get_model -logic ALL]
assert_contains $smt_model "(get-model)" "uvlo smt2 get-model"

set vmt_uvlo [export_smt2 -format vmt -property p_no_glitch_reset]
assert_contains $vmt_uvlo "(set-logic ALL)" "uvlo vmt logic"
assert_contains $vmt_uvlo ":next __mon_areg_comp_state_" "uvlo vmt state next"
assert_contains $vmt_uvlo ":init true" "uvlo vmt init"
assert_contains $vmt_uvlo ":trans true" "uvlo vmt trans"
assert_contains $vmt_uvlo ":invar-property 0" "uvlo vmt invar-property"

set chc_uvlo [export_smt2 -format chc -property p_no_glitch_reset]
assert_contains $chc_uvlo "(set-logic HORN)" "uvlo chc logic"
assert_contains $chc_uvlo "(declare-fun Inv " "uvlo chc Inv"
assert_contains $chc_uvlo "(check-sat)" "uvlo chc check-sat"

set tmp_base "/tmp/formalrnm_reg_export_[pid]"
set f_smt "${tmp_base}.smt2"
set f_vmt "${tmp_base}.vmt"
set f_chc "${tmp_base}.chc.smt2"
write_smt2 $f_smt -depth 5 -property p_no_glitch_reset
::frnm::write_smt2 $f_vmt -format vmt -property p_no_glitch_reset
write_smt2 $f_chc -format chc -property p_no_glitch_reset
if {[read_file_text $f_smt] ne $smt_uvlo} {
    error "REGRESSION FAILED: write_smt2 smt2 file differs from export_smt2"
}
if {[read_file_text $f_vmt] ne $vmt_uvlo} {
    error "REGRESSION FAILED: write_smt2 vmt file differs from export_smt2"
}
if {[read_file_text $f_chc] ne $chc_uvlo} {
    error "REGRESSION FAILED: write_smt2 chc file differs from export_smt2"
}
file delete -force $f_smt $f_vmt $f_chc
puts "  OK (uvlo_monitor smt2/vmt/chc + write_smt2 round-trip)"

# 2. Pure BV FSM (`unreachable_loop_fsm.sv`): QF_BV auto-logic + COI pruning
reset
frnm::read [file join $::designs_dir unreachable_loop_fsm.sv]
expect_elab_ok unreachable_loop_fsm -top unreachable_loop_fsm

set smt_bv_coi   [export_smt2 -depth 4 -property p_never_bad_state]
set smt_bv_nocoi [export_smt2 -depth 4 -property p_never_bad_state -no_coi]
assert_contains $smt_bv_coi "(set-logic QF_BV)" "fsm smt2 QF_BV"
if {[string length $smt_bv_coi] >= [string length $smt_bv_nocoi]} {
    error "REGRESSION FAILED: expected COI export to be smaller than -no_coi export"
}
set vmt_bv [export_smt2 -format vmt -property p_never_bad_state]
assert_contains $vmt_bv "(set-logic QF_BV)" "fsm vmt QF_BV"
puts "  OK (unreachable_loop_fsm QF_BV + COI reduction)"

# 3. $rtoi domain bridge (`bipolar_adc.sv`): linear Int<->BV bridge (`ubv_to_int`)
reset
frnm::read [file join $::designs_dir bipolar_adc.sv]
expect_elab_ok bipolar_adc -top bipolar_adc

foreach fmt {smt2 vmt chc} {
    set out [export_smt2 -format $fmt -depth 2 -property p_neg_truncates_toward_zero]
    assert_contains $out "ubv_to_int" "bipolar_adc $fmt ubv_to_int"
    assert_contains $out "__r2i_k_" "bipolar_adc $fmt r2i aux k"
}
puts "  OK (bipolar_adc \$rtoi domain bridge across smt2/vmt/chc)"

# 4. Cover property export (`prover_parallel_simplepath_stress.sv`)
reset
frnm::read [file join $::designs_dir prover_parallel_simplepath_stress.sv]
expect_elab_ok prover_parallel_simplepath_stress -top prover_parallel_simplepath_stress

set smt_cov [export_smt2 -depth 5 -property c_cnt_3]
assert_contains $smt_cov "SAT = cover witness found" "cover smt2 semantics"
set vmt_cov [export_smt2 -format vmt -property c_cnt_3]
assert_contains $vmt_cov "Cover property 'c_cnt_3'" "cover vmt comment"
set chc_cov [export_smt2 -format chc -property c_cnt_3]
assert_contains $chc_cov "UNSAT = cover reachable" "cover chc semantics"
puts "  OK (cover property export across smt2/vmt/chc)"

# 5. User-defined nettype (`udn_eenet_thevenin.sv`) exports cleanly in all 3 formats
reset
frnm::read [file join $::designs_dir udn_eenet_thevenin.sv]
expect_elab_ok udn_eenet_thevenin -top udn_eenet_thevenin

foreach fmt {smt2 vmt chc} {
    set out [export_smt2 -format $fmt -depth 3]
    assert_contains $out "(set-logic " "udn_eenet $fmt header"
}
puts "  OK (udn_eenet_thevenin smt2/vmt/chc export)"

# 6. Negative usage checks
if {![catch {export_smt2 -format btor2} err]} {
    error "REGRESSION FAILED: expected error for unsupported format btor2"
}
if {![catch {export_smt2 -property nonexistent_prop} err]} {
    error "REGRESSION FAILED: expected error for nonexistent property"
}
if {![catch {write_smt2} err]} {
    error "REGRESSION FAILED: expected usage error for write_smt2 with no path"
}
puts "  OK (negative export error handling)"

regression_done
