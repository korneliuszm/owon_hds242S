// fh_top from configuration with no MCU write (package G): every register of fh_regs.vh read once (+regs, the order
// start_model.py gives), and every output ball's levels over 5 ms, judged by start_model.py against stock's.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_start;
    reg clk10;
    initial clk10 = 0;
    always #50 clk10 = !clk10;
    wire [7:0]  a;
    wire [15:0] d;
    wire        ne, noe, nwe;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    wire        adc_clk_a, adc_clk_b, dac_clk, gen_off, gen_range, gen_offset, lcd_clk, lcd_hsync, lcd_vsync, lcd_de;
    wire        lcd_reset, lcd_cs, lcd_scl, lcd_sda, backlight, buzzer, probe_comp;
    wire [1:0]  adc_route, fe_att, fe_dc, fe_bwl, fe_pos, meter;
    wire [5:0]  fe_gain;
    wire [13:0] dac_d;
    wire [15:0] lcd_rgb;
    fh_top dut (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe),
                .adc_a(8'd0), .adc_b(8'd0), .adc_clk_a(adc_clk_a), .adc_clk_b(adc_clk_b), .adc_route(adc_route),
                .fe_att(fe_att), .fe_gain(fe_gain), .fe_dc(fe_dc), .fe_bwl(fe_bwl), .fe_pos(fe_pos), .dac_d(dac_d),
                .dac_clk(dac_clk), .gen_off(gen_off), .gen_range(gen_range), .gen_offset(gen_offset),
                .lcd_clk(lcd_clk), .lcd_hsync(lcd_hsync), .lcd_vsync(lcd_vsync), .lcd_de(lcd_de), .lcd_rgb(lcd_rgb),
                .lcd_reset(lcd_reset), .lcd_cs(lcd_cs), .lcd_scl(lcd_scl), .lcd_sda(lcd_sda), .backlight(backlight),
                .buzzer(buzzer), .probe_comp(probe_comp), .meter(meter));

    // Every output bit, the first declared port's bit 0 lowest (start_model.py names them in that order)
    localparam N = 65;
    wire [N-1:0] pads = {meter, probe_comp, buzzer, backlight, lcd_sda, lcd_scl, lcd_cs, lcd_reset, lcd_rgb, lcd_de,
                         lcd_vsync, lcd_hsync, lcd_clk, gen_offset, gen_range, gen_off, dac_clk, dac_d, fe_pos, fe_bwl,
                         fe_dc, fe_gain, fe_att, adc_route, adc_clk_b, adc_clk_a};

    // Sampled every 3 ns (no common multiple with the 8 ns and 100 ns clocks below 24 ns): what stocklevels.py's
    // judge needs, over the run and over its second half
    localparam real RUN_NS = 5000000.0;
    reg [N-1:0] first, prev, moved, moved_late, unknown;
    integer     high [0:N-1];
    integer     late, i;
    reg         sampling, half;
    initial begin
        {sampling, half, late, moved, moved_late, unknown} = 0;
        for (i = 0; i < N; i = i + 1) high[i] = 0;
        #1 first = pads;
        prev = pads;
        sampling = 1;
        #(RUN_NS / 2) half = 1;
    end
    always #3 if (sampling) begin
        moved = moved | (pads ^ prev);
        if (half) begin
            moved_late = moved_late | (pads ^ prev);
            late = late + 1;
            for (i = 0; i < N; i = i + 1) high[i] = high[i] + (pads[i] === 1'b1);
        end
        for (i = 0; i < N; i = i + 1) if (pads[i] !== 1'b0 && pads[i] !== 1'b1) unknown[i] = 1'b1;
        prev = pads;
    end

    reg [7:0]  idx;
    reg [15:0] v;
    integer    f, n;
    reg [8*256-1:0] name;
    initial begin
        if (!$value$plusargs("regs=%s", name)) begin
            $display("FAIL start: no +regs");
            $finish;
        end
        wait (dut.rst === 1'b0);
        mcu.read(`R_READY, v);
        while (v !== 16'h0001) mcu.read(`R_READY, v);
        #100000;                                // 0.1 ms on: a setup word sent by itself is long done
        f = $fopen(name, "r");
        n = 0;
        while ($fscanf(f, "%h\n", idx) == 1) begin
            mcu.read(idx, v);
            $display("reg %h %h", idx, v);
            n = n + 1;
        end
        $fclose(f);
        $display("regs read: %0d at %0.3f ms", n, $realtime / 1e6);
        if ($realtime < RUN_NS) #(RUN_NS - $realtime);
        sampling = 0;
        #10;
        $display("pads %0d late %0d", N, late);
        for (i = 0; i < N; i = i + 1)
            $display("pad %0d %b %b %b %b %0d", i, first[i], moved[i], moved_late[i], unknown[i], high[i]);
        $display("PASS start");
        $finish;
    end
endmodule
