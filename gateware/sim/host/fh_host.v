// Top of the host harness's model (gw_model.cpp, docs/gateware-firmware.md step 2): fh_core and the panel's timing in
// one 125 MHz clock, without pads, PLL or vendor cells. Reset, the bus pins and the ADC's bytes come from C++.
// QUICK_MS, 17 bits of clocks a millisecond of the MCU's, makes the quick model (gw_model.h): the panel's frame, the attenuators'
// rest and the counters' gate take their usual milliseconds, shorter ones; captures, trace passes and the bus keep their
// clocks. Its pixel is 6 clocks, the least trace_layer.v takes, its blanking 36 lines of 326 pixels (70,416 clocks): a
// trace pass, 66,000 at most, is still in before the picture. Without it every count is the design's own.
module fh_host #(parameter [31:0] BUILD = 32'h0) (
    input         clk,
    input         rst,          // high for fh_top's 0.5 ms after the lock, driven by the harness
    // The PLL's lock, which the harness can drop: as in the tops read through two registers, and presetting E6 directly
    // verilator lint_off SYNCASYNCNET
    input         lock,
    // verilator lint_on SYNCASYNCNET
    input  [7:0]  bus_a,
    input  [15:0] bus_d,
    input         bus_ne,
    input         bus_noe,
    input         bus_nwe,
    output [15:0] bus_q,
    output        bus_oe,
    input  [7:0]  adc_a_rise,
    input  [7:0]  adc_a_fall,
    input  [7:0]  adc_b_rise,
    input  [7:0]  adc_b_fall,
    output        adc_clk_on,
    output        adc_clk_late,
    output [1:0]  adc_route,    // bit 0 J4 (CH2 to both halves), bit 1 G3 (CH1)
    output reg [5:0] adc_steps, // the ADC clock's phase steps taken, modulo a period
    output        restart,      // RESET_KEY: the harness resets as fh_top does
    output        reboot,
    output [7:0]  reboot_addr,
    output [1:0]  fe_att,
    output [5:0]  fe_gain,
    output [1:0]  fe_dc,
    output [1:0]  fe_bwl,
    output [1:0]  fe_pos,
    output [13:0] dac,
    output        gen_off,
    output        gen_range,
    output        gen_offset,
    output        lcd_reset,
    output        lcd_cs,
    output        lcd_scl,
    output        lcd_sda,
    output        backlight,
    output        buzzer,
    output        probe_comp,
    output [1:0]  meter,
    output        lcd_clk,
    output        lcd_hsync,
    output        lcd_vsync,
    output        lcd_de,
    output [15:0] lcd_rgb
);
    // The PLL's phase step as sim/models/eg_phy_pll.v takes it: busy three clocks after a rising step
    wire       step, earlier;
    reg        step_was;
    reg  [1:0] busy;
    initial begin
        step_was = 1'b0;
        busy = 2'd0;
        adc_steps = 6'd0;
    end
    always @(posedge clk) begin
        if (step && !step_was) busy <= 2'd3;
        else if (busy != 2'd0) busy <= busy - 2'd1;
        if (busy == 2'd2) adc_steps <= earlier ? adc_steps - 6'd1 : adc_steps + 6'd1;
        step_was <= step;
    end

    reg  [1:0] lock_s;
    initial lock_s = 2'b11;
    always @(posedge clk) lock_s <= {lock_s[0], lock};

    wire        live, start, valid, ready, hole, first, last;
    wire [15:0] rgb, below;
    wire [8:0]  px_x;
    wire [7:0]  px_y;
    fh_core #(.BUILD(BUILD)) core (
        .clk(clk), .rst(rst), .pll_lock(lock_s[1]), .bus_a(bus_a), .bus_d(bus_d), .bus_ne(bus_ne), .bus_noe(bus_noe),
        .bus_nwe(bus_nwe), .bus_q(bus_q), .bus_oe(bus_oe), .restart(restart), .reboot(reboot), .reboot_addr(reboot_addr),
        .adc_a_rise(adc_a_rise), .adc_a_fall(adc_a_fall), .adc_b_rise(adc_b_rise), .adc_b_fall(adc_b_fall),
        .adc_clk_on(adc_clk_on), .adc_clk_late(adc_clk_late), .adc_route(adc_route),
        .adc_step(step), .adc_earlier(earlier),
        .adc_step_done(busy == 2'd0),
        .alive(lock), .live(live), .fe_att(fe_att), .fe_gain(fe_gain), .fe_dc(fe_dc), .fe_bwl(fe_bwl),
        .fe_pos(fe_pos), .dac(dac), .gen_off(gen_off), .gen_range(gen_range), .gen_offset(gen_offset),
        .lcd_reset(lcd_reset), .lcd_cs(lcd_cs), .lcd_scl(lcd_scl), .lcd_sda(lcd_sda), .backlight(backlight),
        .buzzer(buzzer), .probe_comp(probe_comp), .meter(meter),
        .px_start(start), .px_valid(valid), .px_ready(ready), .px_rgb(rgb), .px_hole(hole), .px_first(first),
        .px_last(last), .px_x(px_x), .px_y(px_y), .px_below(below));

`ifdef QUICK_MS
    // Two counts deep in fh_core, as the benches set them (tb_front.v): no parameter of the design's own for a test
    // verilator lint_off DEFPARAM
    defparam core.mz.MS = `QUICK_MS;
    defparam core.front.REST_CLKS = 24'd100 * {7'd0, `QUICK_MS};
    // verilator lint_on DEFPARAM
    panel #(.CLKS(5'd6), .RISE(5'd2), .FALL(5'd5), .H_TOTAL(9'd326), .H_FIRST(9'd5), .V_TOTAL(9'd278),
            .V_FIRST(9'd36)) lcd (
`else
    panel lcd (
`endif
        .clk(clk), .rst(rst), .live(live), .start(start), .valid(valid), .ready(ready), .rgb(hole ? below : rgb),
        .pin_clk(lcd_clk), .pin_hsync(lcd_hsync), .pin_vsync(lcd_vsync), .pin_de(lcd_de), .pin_rgb(lcd_rgb),
        .x(px_x), .y(px_y));
    wire unused = &{1'b0, first, last};
endmodule
