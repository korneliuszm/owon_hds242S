# Stage 2's image (rtl/fh_bus_top.v): timing.sdc's clock and bus, without the ports it doesn't have
create_clock -name clk_10m -period 100.000 -waveform {0.000 50.000} [get_ports {clk_10m}]
derive_clocks
set_clock_uncertainty -setup 0.3 [all_clocks]
set_false_path -from [get_ports {bus_a[*] bus_d[*] bus_nwe}]
set_max_delay 15.0 -to [get_ports {bus_d[*]}]
