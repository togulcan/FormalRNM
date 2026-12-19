# FormalRNM Tcl flow for the UVLO monitor benchmark.
# Run with:
#   formalrnm examples/uvlo_monitor.tcl
#   formalrnm -f examples/uvlo_monitor.tcl

read $script_dir/uvlo_monitor.sv
elaborate -top uvlo_monitor

# Configure BMC parameters between elaborate and prove
set_depth 10
prove -vcd uvlo_cex.vcd
