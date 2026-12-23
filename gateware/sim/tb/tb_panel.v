// fh_top with the panel model on its balls. The resident loader's register writes (+writes, from src/lcd.c) and a frame
// must give that frame on the panel with stock's timing, without a write to F8. Then layers, reset, backlight, buzzer
// and the probe output, and every output at its safe level when the clock is gone.
`timescale 1ns/1ps
`include "fh_regs.vh"
`include "build_id.vh"
`include "fh_board.vh"
module tb_panel;
    reg clk10;
    initial clk10 = 0;
    always #50 clk10 = !clk10;
    wire [7:0]  a;
    wire [15:0] d, rgb;
    wire        ne, noe, nwe, px_clk, hs, vs, de, rst_n, cs, scl, sda, light, buzz, comp;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_top dut (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe),
                .adc_a(8'd0), .adc_b(8'd0), .adc_clk_a(), .adc_clk_b(), .adc_route(), .fe_att(), .fe_gain(), .fe_dc(),
                .fe_bwl(),
                .fe_pos(), .lcd_clk(px_clk), .lcd_hsync(hs), .lcd_vsync(vs), .lcd_de(de), .lcd_rgb(rgb),
                .lcd_reset(rst_n), .lcd_cs(cs), .lcd_scl(scl), .lcd_sda(sda), .backlight(light), .buzzer(buzz),
                .probe_comp(comp));
    // panel.v's own margin, 5 clocks (40 ns) either side of the pixel clock's edges: a clock less fails
    panel_model #(.MIN_NS(39.0), .H_TOTAL(`FH_PANEL_H_TOTAL), .H_FIRST(`FH_PANEL_H_FIRST)) lcd (
                                      .px_clk(px_clk), .hsync(hs), .vsync(vs), .de(de), .rgb(rgb), .reset(rst_n),
                                      .cs(cs), .scl(scl), .sda(sda));

    // 48 setup writes: stock waits 5 ms after each, here 60 us, a little more than a transfer takes
    reg [23:0] list [0:127];
    reg [15:0] frame [0:19199], want [0:76799], v;
    reg [8*256-1:0] name;
    integer errors, i, count, sent, bad, last, out;
    realtime t0, high, period;

    // The frame's start leads its first pixel by 16 lines: 114,000 clocks (V12's 121,904), where a trace pass takes up to 66,000
    integer lead, short_lead, leads;
    initial {lead, short_lead, leads} = 0;
    always @(posedge dut.clk) begin
        if (dut.start) lead = 0;
        else lead = lead + 1;
    end
    always @(posedge de) if (lcd.synced && lcd.v == 16) begin     // the model counts the line at the clock after
        leads = leads + 1;
        if (lead < 16 * 19 * `FH_PANEL_H_TOTAL || lead > 16 * 19 * `FH_PANEL_H_TOTAL + 1500) short_lead = short_lead + 1;
    end
    integer in_reset;                         // select low while the panel is in reset
    initial in_reset = 0;
    integer resets;
    initial resets = 0;
    always @(negedge rst_n) resets = resets + 1;
    always @(negedge cs) if (rst_n === 1'b0 && $realtime > 0) begin     // at 0: the simulator's start values
        in_reset = in_reset + 1;
        $display("select fell in the panel's reset at %0t ns", $realtime);
    end
    task word_in(input integer k, input [15:0] w);    // a word reaches the panel within 1 ms
        begin
            fork : seen
                wait (lcd.words == k) disable seen;
                #1000000 disable seen;
            join
            check(lcd.words == k && lcd.word[k - 1] === w, "a setup word");
        end
    endtask

    wire safe = {px_clk, hs, vs, de, rgb, rst_n, cs, scl, sda, light, buzz, comp} === {20'd0, {2{!`FH_PANEL_RESET}}, 2'b11, 3'b000};
    task check(input ok, input [8*48-1:0] what);
        if (!ok) begin
            errors = errors + 1;
            $display("%0s: wrong at %0t", what, $realtime);
        end
    endtask
    task compare(input black);
        begin
            last = lcd.frames;
            fork : shown                          // the first may have been half shown at the change
                wait (lcd.frames == last + 2) disable shown;
                #50000000 disable shown;
            join
            check(lcd.frames == last + 2, "no frames on the panel");
            bad = 0;
            for (i = 0; i < 76800; i = i + 1) if (lcd.picture[i] !== (black ? 16'd0 : want[i])) bad = bad + 1;
            if (bad != 0) $display("%0d pixels wrong", bad);
            errors = errors + bad;
        end
    endtask
    `define MEASURE(line) begin \
        @(negedge line); \
        @(posedge line) t0 = $realtime; \
        @(negedge line) high = $realtime - t0; \
        @(posedge line) period = $realtime - t0; end

    initial begin
        errors = 0;
        #1 check(safe, "before the first clock");
        if (!$value$plusargs("writes=%s", name)) $fatal(1, "no +writes");
        $readmemh(name, list);
        if (!$value$plusargs("frame=%s", name)) $fatal(1, "no +frame");
        $readmemh(name, frame);
        if (!$value$plusargs("want=%s", name)) $fatal(1, "no +want");
        $readmemh(name, want);
        if (!$value$plusargs("out=%s", name)) $fatal(1, "no +out");
        out = $fopen(name, "w");
        wait (dut.lock === 1'b1);
        check(safe, "in reset");
        v = 16'd0;                                // the loader writes as soon as READY reads 1
        while (v !== 16'd1) mcu.read(`R_READY, v);
        t0 = $realtime;
        fork
            if (`FH_PANEL_RESET)
                @(posedge rst_n) check($realtime - t0 > 0.1535e6 && $realtime - t0 < 0.1545e6, "the panel's reset");
        join_none
        sent = 0;
        for (i = 0; list[i] !== 24'hFFFFFF; i = i + 1) begin
            mcu.write(list[i][23:16], list[i][15:0]);
            if (list[i][23:16] == `R_PANEL_SETUP) begin
                sent = sent + 1;
                word_in(sent, list[i][15:0]);
            end
        end
        `MEASURE(px_clk)
        check(period == 19 * 8 && (high == 9 * 8 || high == 10 * 8), "the pixel clock");
        check(sent == 48, "the number of setup words");
        mcu.write(`R_LCD_WRITE, 16'd1);
        for (i = 0; i < 19200; i = i + 1) mcu.write(`R_LCD_DATA, frame[i]);
        mcu.write(`R_LCD_WRITE, 16'd0);
        compare(0);
        for (i = 0; i < 76800; i = i + 1) $fwrite(out, "%h\n", lcd.picture[i]);
        $fclose(out);

        mcu.write(`R_LAYERS, 16'd2);              // the MCU's frame off
        compare(1);
        mcu.write(`R_LAYERS, 16'd3);
        mcu.read(`R_LAYERS, v);
        check(v === 16'd3, "layers read back");

        // A word starts 18 clocks of 10 MHz after its write, as stock's, from any moment
        for (i = 0; i < 5; i = i + 1) begin
            #(100000 + 700 * i) mcu.write(`R_PANEL_SETUP, 16'h0F00 + i);
            t0 = $realtime;
            @(negedge cs) check($realtime - t0 > 1750 && $realtime - t0 < 1850, "a word's start");
            @(posedge cs) check($realtime - t0 > 52900 && $realtime - t0 < 53100, "a word's end");
        end
        // Two setup writes at once: the second waits; a third one before it has started replaces it
        #1000 sent = lcd.words;
        mcu.write(`R_PANEL_SETUP, 16'h1234);
        #5000 mcu.write(`R_PANEL_SETUP, 16'h5678);
        mcu.write(`R_PANEL_SETUP, 16'h9ABC);
        mcu.read(`R_PANEL_SETUP, v);
        check(v === 16'd1, "setup port busy");
        #120000 mcu.read(`R_PANEL_SETUP, v);
        check(v === 16'd0 && lcd.words == sent + 2 && lcd.word[sent] === 16'h1234 && lcd.word[sent + 1] === 16'h9ABC,
              "setup words close together");

        // The first list's backlight is 300
        `MEASURE(light)
        check(high == 300 * 12 * 8 && period == 1001 * 12 * 8, "backlight at 300");
        mcu.write(`R_BACKLIGHT, 16'd2000);
        #200000 `MEASURE(light)
        check(high == 1000 * 12 * 8 && period == 1001 * 12 * 8, "backlight at its limit");
        mcu.read(`R_BACKLIGHT, v);
        check(v === 16'd1000, "backlight read back");
        mcu.write(`R_BACKLIGHT, 16'd0);
        #200000 count = 0;
        fork : dark
            #200000 disable dark;
            forever @(light) count = count + 1;
        join
        check(count == 0 && light === 1'b0, "backlight at 0");
        mcu.write(`R_BACKLIGHT, 16'd500);
        check(buzz === 1'b0, "buzzer off");
        mcu.write(`R_BUZZER, 16'd1);
        `MEASURE(buzz)
        check(high == 250000 && period == 500000, "buzzer");
        `MEASURE(comp)
        check(high == 500000 && period == 1000000, "probe output");

        mcu.write(`R_PANEL_RESET, 16'd1);         // the main image resets the panel again
        t0 = $realtime;
        #1000 check(rst_n === !`FH_PANEL_RESET, "reset by F8");
        mcu.write(`R_PANEL_SETUP, 16'h4321);      // a word right after F8 waits for the reset's end
        if (`FH_PANEL_RESET) @(posedge rst_n) check($realtime - t0 > 0.1535e6 && $realtime - t0 < 0.1545e6,
                                                    "the length of F8's reset");
        word_in(lcd.words + 1, 16'h4321);
        check(in_reset == 0, "no transfer in reset");
        check(`FH_PANEL_RESET || resets == 0, "V12's reset ball low");
        check(lcd.errors == 0, "the panel's timing");
        check(leads > 3 && short_lead == 0, "the start's lead on the first line");

        lcd.synced = 0;                           // the model stops judging
        force clk10 = 1'b0;                       // no reference: the PLL unlocks, and its output may stop anywhere
        wait (dut.lock === 1'b0);
        force dut.clk = 1'b0;
        #10 check(safe, "with the clock gone");

        if (errors == 0) $display("PASS panel");
        else $display("FAIL panel: %0d", errors);
        $finish;
    end
endmodule
