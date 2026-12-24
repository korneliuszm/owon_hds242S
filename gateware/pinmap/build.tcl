# TD flow for the mapping gateware, run by pinmap/run.py --td. run.py --bitstream adds the bitgen line.
import_device eagle_20.db -package EG4X20BG256
read_hdl -file {rtl/pinmap_core.v rtl/fpga_reboot.v rtl/pinmap_top.v} -top pinmap_top
read_adc pins.adc
optimize_rtl
read_sdc timing.sdc
optimize_gate
legalize_phy_inst
place
route
report_area -io_info -file route.area
update_timing -mode final
report_timing_summary -file route.timing
check_timing -verbose -file check.timing
puts "FREEHDS: build finished"
