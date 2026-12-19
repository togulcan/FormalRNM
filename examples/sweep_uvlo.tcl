# FormalRNM Tcl example demonstrating single elaboration + iterative prove loop.
# Run with:
#   formalrnm examples/sweep_uvlo.tcl

read $script_dir/uvlo_monitor.sv
set top [elaborate -top uvlo_monitor]

# Elaborate once, then inspect/prove each property individually
foreach prop {p_reset_when_low p_no_glitch_reset} {
    set status [prove -depth 10 -property $prop]
    puts "Property $prop on $top => $status"
}
