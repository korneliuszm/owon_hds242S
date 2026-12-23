# Anlogic TD batch flow, run by tools/gw_build.py in a folder holding rtl/, constraints/ and sources.tcl (the top, its
# pin file, its timing constraints, the place seed, whether it may be loaded, and the Verilog files). A bitstream is
# written only when constraints/pins.adc exists and the top drives no more than its bench stage allows ($loadable;
# constraints/README.md).
import_device eagle_20.db -package EG4X20BG256
source sources.tcl
read_hdl -file $sources -top $top
set pins [expr {[file exists constraints/pins.adc] && $loadable}]
read_adc $pin_file
optimize_rtl
report_area -file rtl.area
read_sdc $sdc
# Medium, TD's default, left the design of 2026-12-20 at 10,001 slices of 9,800; high at 8,696, the same netlist
set_param gate opt_area high
optimize_gate
legalize_phy_inst
report_area -file gate.area
# sources.tcl's seed: gw_build.py tries 0-3 until one meets timing, and puts it in BUILD (docs/development.md)
set_param place seed $seed
place
route
report_area -io_info -file route.area
update_timing -mode final
report_timing_summary -file route.timing
check_timing -verbose -file check.timing
report_timing_exception -file exception.timing
# TD folds the multi-boot cell into its own config_inst
puts "FREEHDS: rebootn reaches: [get_cells -of [get_nets {reload/rebootn}]]"
if {$pins} {
    bitgen -bit $top.bit -bin $top.bin -no_date_info
} else {
    puts "FREEHDS: no pins.adc or not a stage's top, so no bitstream"
}
puts "FREEHDS: build finished"
