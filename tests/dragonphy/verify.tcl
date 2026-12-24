# SPDX-License-Identifier: MIT
# Receiver datapath and clock recovery loop of the DragonPHY high-speed link.

source [file join [file dirname [info script]] .. regression common.tcl]
set dir [file dirname [file normalize [info script]]]

# --- Receiver: every lane recovers its bit in spite of interference and noise ------------------
foreach f {signed_buffer signed_flatten_buffer comb_ffe comb_comp} { read_sv $dir/rtl/$f.sv }
read_sv $dir/receiver.sv
expect_elab_ok receiver -top receiver
if {[set res [prove -engine kinduction -depth 3]] ne "PROVEN"} {
    error "receiver: expected all lanes to be PROVEN, got $res"
}

# Too much noise must break it.
expect_elab_ok receiver -top receiver -param NOISE=0.8
expect_fail {checks.lane[3].a_bit} 3

# --- Clock recovery loop -----------------------------------------------------------------------
reset
foreach f {const_pack cdr_debug_intf mm_pd mm_cdr} { read_sv $dir/rtl/$f.sv }
read_sv $dir/clock_recovery.sv
expect_elab_ok clock_recovery -top clock_recovery
expect_proven a_detector_range 4
expect_proven a_symmetric 4
expect_proven a_phase_step 4
expect_covered c_phase_moves 4

# Without the clamp, the phase may jump.
expect_elab_ok clock_recovery -top clock_recovery -param EN_CLAMP=1'b0
expect_fail a_phase_step 4

regression_done
