# The oscillator's fastest: 290 MHz + 30 % (DS300 table 3-22). NE and NOE switch the data pads directly: 25 ns is what
# the MCU leaves between a read and its next write's data (2 + 5 HCLK, docs/gateware-registers.md), with room.
create_clock -name osc -period 2.650 [get_nets {osc}]
derive_clocks
set_clock_uncertainty -setup 0.3 [all_clocks]
set_max_delay 25.0 -to [get_ports {bus[*]}]
