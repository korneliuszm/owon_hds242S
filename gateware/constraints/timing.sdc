# The bus is asynchronous: bus_slave samples it in the pads' own registers, so its inputs have no clock to be timed
# against. What must be short is the way to the data pads, from our output register and from NE and NOE, which switch
# them on and off directly: docs/gateware-registers.md counts 15 ns. No false path may start at NE or NOE: it wins
# over the max delay (found 2026-12-17; tools/gw_build.py now refuses ignored constraints).
create_clock -name clk_10m -period 100.000 -waveform {0.000 50.000} [get_ports {clk_10m}]
derive_clocks
set_clock_uncertainty -setup 0.3 [all_clocks]
set_false_path -from [get_ports {bus_a[*] bus_d[*] bus_nwe}]
set_max_delay 15.0 -to [get_ports {bus_d[*]}]
set_false_path -to [get_ports {lcd_clk lcd_rgb[*] fe_att[*] fe_gain[*] fe_dc[*] fe_bwl[*] fe_pos[*]}]
# on and late cross into the ADC's stepped clock only through clock_out's two registers
set_false_path -from [get_clocks {pll/pll.clkc[0]}] -to [get_clocks {pll/pll.clkc[1]}]
set_false_path -to [get_ports {lcd_hsync lcd_vsync lcd_de lcd_reset lcd_cs lcd_scl lcd_sda backlight buzzer probe_comp}]
# The DAC's data and its clock leave pad registers of the same clock, the clock half a period later: fixed pad-to-pad
# skew, so no delay to time. tools/gw_build.py fails the build if one of them leaves its pad register
set_false_path -to [get_ports {dac_d[*] dac_clk gen_off gen_range gen_offset}]
