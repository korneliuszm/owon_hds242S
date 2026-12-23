# fh_bench_top's (stage 3 on): timing.sdc without the outputs of the groups still shut
create_clock -name clk_10m -period 100.000 -waveform {0.000 50.000} [get_ports {clk_10m}]
derive_clocks
set_clock_uncertainty -setup 0.3 [all_clocks]
set_false_path -from [get_ports {bus_a[*] bus_d[*] bus_nwe}]
set_max_delay 15.0 -to [get_ports {bus_d[*]}]
# on and late cross into the ADC's stepped clock only through clock_out's two registers
set_false_path -from [get_clocks {pll/pll.clkc[0]}] -to [get_clocks {pll/pll.clkc[1]}]
set_false_path -to [get_ports {lcd_clk lcd_rgb[*] lcd_hsync lcd_vsync lcd_de lcd_reset lcd_cs lcd_scl lcd_sda}]
set_false_path -to [get_ports {backlight buzzer probe_comp}]
set_false_path -to [get_ports {fe_att[*] fe_gain[*] fe_dc[*] fe_bwl[*] fe_pos[*]}]
set_false_path -to [get_ports {dac_d[*] dac_clk gen_off gen_range gen_offset}]     # as in timing.sdc
