// Stage 2's core (docs/gateware-bench.md): the bus with fh_core's read latency, the system registers (ID, VERSION,
// BUILD, STATUS, SCRATCH, READY, reload, lock) and the ADC port read live. Nothing in it drives a ball.
`include "fh_regs.vh"
module fh_bus_core #(
    parameter [15:0] VERSION = 16'h8001,  // bit 15: the bus-only image; the firmware then drives nothing
    parameter [31:0] BUILD = 32'h0
) (
    input             clk,
    input             rst,
    input             pll_lock,
    input      [7:0]  bus_a,
    input      [15:0] bus_d,
    input             bus_ne,
    input             bus_noe,
    input             bus_nwe,
    output     [15:0] bus_q,
    output            bus_oe,
    output            restart,
    output            reboot,
    output     [7:0]  reboot_addr,
    input      [7:0]  adc_a_rise,   // the ADC's data balls, through the pads' DDR registers
    input      [7:0]  adc_a_fall,
    input      [7:0]  adc_b_rise,
    input      [7:0]  adc_b_fall
);
    wire        wr, rd_end, rd_busy, unlocked;
    wire [7:0]  wa, ra;
    wire [15:0] wd, rd_sys, rd_adc;
    wire [4:1]  open;
    reg  [15:0] rd;

    // As fh_core: three clocks from address to answer, so the bus is timed as the full image's
    bus_slave #(.RD_LATENCY(3), .LONG(`R_RD_DATA)) bus (
        .clk(clk), .rst(rst), .pin_a(bus_a), .pin_d(bus_d), .pin_ne(bus_ne), .pin_noe(bus_noe), .pin_nwe(bus_nwe),
        .pin_q(bus_q), .pin_oe(bus_oe), .wr(wr), .wr_addr(wa), .wr_data(wd), .rd_addr(ra), .rd_data(rd),
        .rd_end(rd_end), .rd_busy(rd_busy));

    sys_regs #(.VERSION(VERSION), .BUILD(BUILD)) sys (
        .clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd(rd_sys), .pll_lock(pll_lock),
        .unlocked(unlocked), .open(open), .restart(restart), .reboot(reboot), .reboot_addr(reboot_addr));

    // The MXT2088 has no test pattern of its own: ADC_LIVE gives the balls as they are (no ADC clock here, so
    // whatever the ADC holds), or with ADC_DATA bit 1 the port's own clock count
    wire              clk_on, clk_late;
    wire        [1:0] route;        // the group stays shut here: low
    wire signed [7:0] s_a, s_b;
    adc_port adc (.clk(clk), .rst(rst), .alive(1'b1), .open(1'b0), .wr(wr), .wr_hw(1'b0), .wa(wa), .wd(wd[6:0]),
                  .ra(ra), .rd(rd_adc), .pin_route(route), .a_rise(adc_a_rise),
                  .a_fall(adc_a_fall), .b_rise(adc_b_rise), .b_fall(adc_b_fall),
                  .clk_on(clk_on), .clk_late(clk_late), .s_a(s_a), .s_b(s_b));

    always @(posedge clk) rd <= rd_sys | rd_adc;
    wire unused = &{1'b0, rd_end, rd_busy, unlocked, open, clk_on, clk_late, route, s_a, s_b};
endmodule
