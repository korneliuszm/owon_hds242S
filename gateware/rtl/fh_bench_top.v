// The image of the bench stages from 3 on (docs/gateware-bench.md): fh_top driving only the groups that have passed
// and those under test. One image for stages 5 to 7 (owner, 2026-12-19): it drives every group fh_top does, and the
// firmware's BENCH_GROUPS opens them one at a time; a shut group stands at stock's levels after configuration, the
// generator's at stock's off (0 V) instead. A new group opens here, in tools/gw_build.py TOPS and in drivers.py OPENED.
`include "build_id.vh"
`include "fh_board.vh"
module fh_bench_top (
    input         clk_10m,
    input  [7:0]  bus_a,
    inout  [15:0] bus_d,
    input         bus_ne,
    input         bus_noe,
    input         bus_nwe,
    input  [7:0]  adc_a,
    input  [7:0]  adc_b,
    output        adc_clk_a,
    output        adc_clk_b,
    output [1:0]  adc_route,
    output [1:0]  fe_att,
    output [5:0]  fe_gain,
    output [1:0]  fe_dc,
    output [1:0]  fe_bwl,
    output [1:0]  fe_pos,
    output [13:0] dac_d,
    output        dac_clk,
    output        gen_off,
    output        gen_range,
    output        gen_offset,
    output        lcd_clk,
    output        lcd_hsync,
    output        lcd_vsync,
    output        lcd_de,
    output [15:0] lcd_rgb,
    output        lcd_reset,
    output        lcd_cs,
    output        lcd_scl,
    output        lcd_sda,
    output        backlight,
    output        buzzer,
    output        probe_comp,
    output [1:0]  meter
);
    wire clk, clk_adc, lock, step, earlier, step_done;
    pll_125 pll (.clk_10m(clk_10m), .clk_125m(clk), .clk_adc(clk_adc), .lock(lock), .step(step), .earlier(earlier),
                 .step_done(step_done));

    // Reset until the PLL has been locked for 0.5 ms, and again whenever it loses lock: a loss clears lock_s directly,
    // so one shorter than a clock counts too
    reg [1:0] lock_s;
    reg [16:0] up;
    initial begin
        lock_s = 2'b00;
        up = 17'd0;
    end
    wire      rst = !up[16];
    wire      restart;                       // the MCU's RESET_KEY
    always @(posedge clk or negedge lock)
        if (!lock) lock_s <= 2'b00;
        else lock_s <= {lock_s[0], 1'b1};
    always @(posedge clk) begin
        if (!lock_s[1] || restart) up <= 17'd0;
        else if (rst) up <= up + 17'd1;
    end

    wire [15:0] q;
    wire        oe;
    assign bus_d = oe ? q : 16'hzzzz;

    wire        adc_on, adc_late;
    clock_out adc_ca (.clk(clk_adc), .alive(lock), .on(adc_on), .late(1'b0), .pin(adc_clk_a));
    clock_out adc_cb (.clk(clk_adc), .alive(lock), .on(adc_on), .late(adc_late), .pin(adc_clk_b));
    clock_out dac_c (.clk(clk), .alive(lock), .on(1'b1), .late(1'b1), .pin(dac_clk));   // from the lock on, as stock's
    wire [7:0]  a_rise, a_fall, b_rise, b_fall;
    ddr_in adc_da (.clk(clk), .pin(adc_a), .rise(a_rise), .fall(a_fall));
    ddr_in adc_db (.clk(clk), .pin(adc_b), .rise(b_rise), .fall(b_fall));

    wire        live, reboot, start, valid, ready, hole, first, last;
    wire [7:0]  reboot_addr;
    wire [15:0] rgb, below;
    wire [8:0]  px_x;
    wire [7:0]  px_y;
    fh_core #(.BUILD(`FH_BUILD_ID), .PANEL_RESET(`FH_PANEL_RESET)) core (
        .clk(clk), .rst(rst), .pll_lock(lock_s[1]), .bus_a(bus_a), .bus_d(bus_d), .bus_ne(bus_ne),
        .bus_noe(bus_noe), .bus_nwe(bus_nwe), .bus_q(q), .bus_oe(oe), .restart(restart),
        .reboot(reboot), .reboot_addr(reboot_addr),
        .adc_a_rise(a_rise), .adc_a_fall(a_fall), .adc_b_rise(b_rise),
        .adc_b_fall(b_fall), .adc_clk_on(adc_on), .adc_clk_late(adc_late), .adc_route(adc_route),
        .adc_step(step), .adc_earlier(earlier),
        .adc_step_done(step_done),
        .alive(lock), .live(live), .fe_att(fe_att), .fe_gain(fe_gain), .fe_dc(fe_dc), .fe_bwl(fe_bwl),
        .fe_pos(fe_pos),
        .dac(dac_d), .gen_off(gen_off), .gen_range(gen_range), .gen_offset(gen_offset),
        .lcd_reset(lcd_reset), .lcd_cs(lcd_cs), .lcd_scl(lcd_scl), .lcd_sda(lcd_sda), .backlight(backlight),
        .buzzer(buzzer), .probe_comp(probe_comp), .meter(meter),
        .px_start(start), .px_valid(valid), .px_ready(ready), .px_rgb(rgb), .px_hole(hole), .px_first(first),
        .px_last(last), .px_x(px_x), .px_y(px_y), .px_below(below));

    fpga_reboot reload (.clk(clk), .rst(rst), .request(reboot), .flash_addr(reboot_addr));

    panel #(.H_TOTAL(`FH_PANEL_H_TOTAL), .H_FIRST(`FH_PANEL_H_FIRST)) lcd (
               .clk(clk), .rst(rst), .live(live), .start(start), .valid(valid), .ready(ready), .rgb(hole ? below : rgb),
               .pin_clk(lcd_clk), .pin_hsync(lcd_hsync), .pin_vsync(lcd_vsync), .pin_de(lcd_de), .pin_rgb(lcd_rgb),
               .x(px_x), .y(px_y));
    wire unused = &{1'b0, first, last};
endmodule
