# SPDX-License-Identifier: MIT
# Complete ADC controller of the OpenTitan Earl Grey chip, with its bus interface and registers.

source [file join [file dirname [info script]] .. regression common.tcl]
set dir [file dirname [file normalize [info script]]]
set core [file join $dir .. opentitan_adc_ctrl]
set adc [file join $dir .. opentitan_adc]

set packages {}
set modules {}
foreach f [lsort [glob $core/rtl/*.sv $dir/rtl/*.sv]] {
    if {[string match *_pkg.sv $f]} { lappend packages $f } else { lappend modules $f }
}

# Returns a temporary copy of a file in sva/ with changes, given as pairs of a regular expression
# and its replacement. Each expression must match.
proc adapted {name args} {
    set in [open $::dir/sva/$name]
    set text [read $in]
    close $in
    foreach {from to} $args {
        if {![regsub -all $from $text $to text]} { error "$name: '$from' not found" }
    }
    set out [file tempfile path $name]
    puts $out $text
    close $out
    return $path
}

# Loads the RTL and our `files`. `assumed` is the sum of the lemma groups to assume (lemma.svh).
proc load {top assumed files args} {
    global dir adc packages modules
    reset
    set_vacuity 0
    set_jobs 4
    add_define ANALOGSIM
    add_define ASSUMED=$assumed
    add_include $adc/rtl
    add_include $dir
    # Packages that use other packages come last.
    read_sv $adc/ast_pkg.sv
    foreach late {0 1} {
        foreach f $::packages {
            if {[string match */tlul_pkg.sv $f] == $late} { read_sv $f }
        }
    }
    foreach f $modules { read_sv $f }
    read_sv $adc/rtl/adc.sv $adc/rtl/adc_ana.sv
    foreach f $files { read_sv [file join $dir $f] }
    expect_elab_ok $top -top $top {*}$args
}

# A name stands for all assertions with this label, for example in every clock crossing.
proc proven {depth names} {
    foreach p $names { expect_proven $p $depth }
}

# --- Clock crossing of one register, with two unrelated clocks ------------------------------------
set crossing {SrcAckBusyChk_A BusySrcReqChk_A}
set crossing_history {SrcPulseCheck_M DstPulseCheck_A}
foreach {hw_writes names history} {
    0 {} {}
    1 {Not_Dst_req_q_while_dst_req_i_A DstAckReqChk_A SyncReqAckAckNeedsReq}
      {DstUpdateReqCheck_A HwIdSelCheck_A SyncReqAckHoldReq}
} {
    set files {cdc_block.sv cdc_checks.sv}
    load cdc_block 0 $files -param HW_WRITES=1'b$hw_writes
    set_multiclock 1
    proven 3 l_token
    load cdc_block 1 $files -param HW_WRITES=1'b$hw_writes
    set_multiclock 1
    proven 3 [concat $crossing $names]
    # Any number of ticks may lie between two clock edges, which only Spacer can handle here.
    foreach p [concat $crossing_history $history] {
        if {[set res [prove -engine spacer -depth 4 -property $p]] ne "PROVEN"} {
            error "$p: expected PROVEN with two clocks, got $res"
        }
        puts "  OK (PROVEN for unrelated clocks): $p"
    }
}

# --- Alert sender, for all inputs -----------------------------------------------------------------
set sender {-param AsyncOn=1'b1 -param IsFatal=1'b1 -param SkewCycles=1}
load prim_alert_sender 0 alert_checks.sv {*}$sender
proven 3 l_state
load prim_alert_sender 1 alert_checks.sv {*}$sender
clear_property
if {[set res [prove -engine kinduction -depth 8]] ne "PROVEN"} {
    error "alert sender: expected all assertions to be PROVEN, got $res"
}
puts "  OK (PROVEN unbounded): alert sender"

# --- Bus protocol, for all inputs that the protocol allows ----------------------------------------
# OpenTitan's checker on the block that answers the bus; a_bus shows that this block is connected
# directly to the bus of the controller. Changes to the checker:
# - An error response must come in the next cycle instead of at some time, which is stronger.
# - No cover properties, and no check at the end of a simulation.
proc load_bus {assumed} {
    set protocol [adapted tlul_assert.sv \
        {s_eventually \(} {(} {(`define TLUL_COVER\(SEQ\))[^\n]*} {\1} {`ASSERT_FINAL\([^\n]*} {}]
    load tlul_adapter_reg $assumed [list $protocol bus_checks.sv] -param RegAw=7 -param RegDw=32
    file delete $protocol
}
load_bus 0
proven 2 l_pending
load_bus 1
clear_property
set_vacuity 1
if {[set res [prove -engine kinduction -depth 3]] ne "PROVEN"} {
    error "bus protocol: expected all assertions to be PROVEN, got $res"
}
puts "  OK (PROVEN unbounded): bus protocol"

# --- Complete controller --------------------------------------------------------------------------
set files {adc_ctrl_system.sv cdc_checks.sv checks.sv}
load adc_ctrl_system 0 $files
proven 4 {l_token l_powerup_time l_powerup_count l_sample_count l_value0 l_value1 l_interrupt
          l_accepted a_no_we_error a_bus}
expect_fail a_immediate 5
expect_covered c_arrived 8
load adc_ctrl_system 2 $files
proven 3 l_oneshot
load adc_ctrl_system 65 $files
proven 3 l_config

# OpenTitan's assertions about resets, from a separate file. There, a flag marks the first clock
# edge of a reset; here, it is set during the whole reset, which is stronger. No lemma is assumed,
# because l_sample_count would hide a counter that is not reset.
set resets [adapted adc_ctrl_fsm_sva_if.sv \
    {^} "`include \"prim_assert.sv\"\n" \
    {bit start_of_reset;.*start_of_reset <= 0;\s*end} {wire start_of_reset = !rst_aon_ni;}]
load adc_ctrl_system 0 [concat $files $resets fsm_checks.sv]
file delete $resets
proven 3 {
    FsmStateSwReset_A PwrupTimerCntSwReset_A WakeupTimerCntSwReset_A NpSampleCntSwReset_A
    LpSampleCntSwReset_A FsmDebugOut_A
    FsmStateHwReset_A PwrupTimerCntHwReset_A WakeupTimerCntHwReset_A NpSampleCntHwReset_A
    LpSampleCntHwReset_A
}

# From the bus and the pins to the wake-up.
load adc_ctrl_system 201 $files
proven 2 {a_window0 a_window1 a_enabled}

# OpenTitan's own assertions, except for
# - those of the alert sender, see above;
# - ChannelStableOnAdcEn_A: ../opentitan_adc_ctrl proves it for registers that change at any time,
#   as long as the power-up time is at least 6, which is l_powerup_time;
# - FpvSecCmRegWeOnehotCheck_A: it says what happens after an error that a_no_we_error rules out;
# - those that a signal is known (`$isunknown`), which mean nothing without unknown bits.
load adc_ctrl_system 53 $files
proven 3 {
    a_cause
    SrcAckBusyChk_A BusySrcReqChk_A SrcPulseCheck_M DstPulseCheck_A
    Not_Dst_req_q_while_dst_req_i_A DstAckReqChk_A DstUpdateReqCheck_A HwIdSelCheck_A
    SyncReqAckHoldReq SyncReqAckAckNeedsReq
    MatchCheck00_A MatchCheck01_A MatchCheck10_A MatchCheck11_A NpCntClrPwrDn_A NpCntClrMisMatch_A
    AdcChnselOneHot_A NoChannelWhileDisabled_A MaxFilters_A IntrTKind_A NumSources_A
    en2addrHit reAfterRv rePulse wePulse Onehot0Check_A EnableCheck_A AddrWidth_A AddrRange_A
    AddrImpliesEnable_A AssertConnected_A AllowedLatency_A MatchedWidth_A dataWidthOnly32_A
    DataWidthCheck_A PayLoadWidthCheck RspZero_A UserZero_A
}

regression_done
