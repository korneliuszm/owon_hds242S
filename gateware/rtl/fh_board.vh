// What differs between the boards, all at the panel. FH_V12 comes with build_id.vh: tools/gw_build.py defines it for
// FREEHDS_BOARD=HDS242S_V12 (1 MB MCU), whose stock image was traced on 2026-12-23
// (hds242s/docs/port-v12-differences.md): longer lines, a later picture, and the panel's reset ball always high.
`ifdef FH_V12
`define FH_PANEL_H_TOTAL 9'd401
`define FH_PANEL_H_FIRST 9'd75
`define FH_PANEL_RESET   1'b0
`else
`define FH_PANEL_H_TOTAL 9'd375
`define FH_PANEL_H_FIRST 9'd49
`define FH_PANEL_RESET   1'b1
`endif
