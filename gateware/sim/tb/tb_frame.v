// The frame path: +frame and +palette in over the bus, the stream (stuttering ready) to +out; the gate, odd frames, the
// frame read back and rewritten while streaming, and the composed screen read back (SHOT_*) against stock's rule.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_frame;
    reg clk, rst;
    initial begin
        clk = 0;
        rst = 1;
    end
    always #4 clk = !clk;
    wire [7:0]  a;
    wire [15:0] d, q, rgb, below;
    wire        ne, noe, nwe, oe, valid, hole, first, last, reboot;
    wire [7:0]  reboot_addr;
    reg         start, ready;
    assign d = oe ? q : 16'hzzzz;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_core dut (.clk(clk), .rst(rst), .pll_lock(1'b1), .alive(1'b1), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe),
                 .bus_nwe(nwe), .adc_a_rise(8'd0), .adc_a_fall(8'd0), .adc_b_rise(8'd0),
                 .adc_b_fall(8'd0), .adc_clk_on(), .adc_clk_late(), .adc_route(), .adc_step(), .adc_earlier(),
                 .adc_step_done(1'b1), .bus_q(q), .bus_oe(oe), .reboot(reboot), .reboot_addr(reboot_addr),
                 .px_start(start), .px_valid(valid), .px_ready(ready), .px_rgb(rgb), .px_hole(hole),
                 .px_first(first), .px_last(last), .px_x(9'd0), .px_y(8'd0), .px_below(below));

    reg [15:0] frame [0:19199];
    reg [15:0] pal [0:12];
    reg [8*256-1:0] name;
    integer out, i, n, errors, seed, stutter, stalls;
    always @(posedge clk) ready <= stutter == 0 || $unsigned($random(seed)) % 4 != 0;
    always @(posedge clk) if (stutter != 0 && !ready) stalls = stalls + 1;     // the stutter must stall

    always @(posedge clk) if (dut.f_we && dut.f_wa >= 19200) errors = errors + 1;  // past the store's end

    // No write in a clock the panel reads the store: what the block would give for the word isn't known
    integer waits = 0;
    always @(posedge clk) begin
        if (dut.store.a_we && dut.store.re) errors = errors + 1;
        if (dut.port.pend && dut.f_re) waits = waits + 1;
    end

    reg [15:0] held;
    reg        waiting;
    always @(posedge clk) begin                   // a pixel not yet taken must not change
        if (waiting && valid && {rgb} !== held && !start) errors = errors + 1;
        waiting <= valid && !ready && !start;
        held <= rgb;
    end

    task send(input integer words, input integer salt);
        integer k;
        begin
            mcu.write(`R_LCD_WRITE, 16'd1);
            for (k = 0; k < words; k = k + 1) mcu.write(`R_LCD_DATA, k < 19200 ? frame[k] ^ salt : 16'h5555);
            mcu.write(`R_LCD_WRITE, 16'd0);
        end
    endtask
    task take(input integer write_out);           // one frame from the stream
        integer w, at, clocks;
        begin
            @(negedge clk) start = 1;
            @(negedge clk) start = 0;
            n = 0;
            clocks = 0;
            while (n < 76800 && clocks < 400000) begin
                @(posedge clk);
                clocks = clocks + 1;
                if (valid && ready) begin
                    at = (n / 4);
                    w = n % 4 == 0 ? frame[at][7:4] : n % 4 == 1 ? frame[at][3:0] : n % 4 == 2 ? frame[at][15:12] :
                        frame[at][11:8];
                    if (hole !== (w == 0) || first !== (n == 0) || last !== (n == 76799) ||
                        rgb !== (w == 1 ? 16'hFFFF : w < 3 ? 16'h0000 : pal[w - 3])) errors = errors + 1;
                    if (write_out) $fwrite(out, "%h\n", hole ? 16'h0000 : rgb);
                    n = n + 1;
                end
            end
            if (n != 76800) errors = errors + 1;
            if (stutter == 0 && clocks > 76800 + 8) errors = errors + 1;   // a pixel every clock
            repeat (10) @(posedge clk) if (valid) errors = errors + 1;     // and nothing after the last
        end
    endtask

    reg [15:0] got;
    integer    b, k, at, bad, bands_done, grid = 0;
    // What the panel shows at pixel p with only the graticule below: stock's border, ticks, dots and axes
    function [15:0] shown(input integer p);
        integer x, y;
        reg area, edge_, dot;
        begin
            x = p % 320;
            y = p / 320;
            area = x >= 11 && x <= 310 && y >= 20 && y <= 219;
            edge_ = ((x == 10 || x == 311) && y >= 19 && y <= 220) || ((y == 19 || y == 220) && x >= 10 && x <= 311) ||
                    (area && (((y <= 21 || y >= 218) && (x - 10) % 5 == 0 && x != 310) ||
                              ((x <= 12 || x >= 309) && (y - 19) % 5 == 0 && y != 219)));
            dot = area && x != 310 && y != 219 &&
                  ((((x - 10) % 25 == 0 || (x >= 159 && x <= 161)) && (y - 19) % 5 == 0) ||
                   (((y - 19) % 25 == 0 || (y >= 118 && y <= 120)) && (x - 10) % 5 == 0));
            case (frame_value(p))
                4'd0: shown = edge_ ? pal[7] : dot ? 16'h1357 : 16'h0000;
                4'd1: shown = 16'hFFFF;
                4'd2: shown = 16'h0000;
                default: shown = pal[frame_value(p) - 3];
            endcase
        end
    endfunction
    function [3:0] frame_value(input integer p);
        frame_value = p % 4 == 0 ? frame[p / 4][7:4] : p % 4 == 1 ? frame[p / 4][3:0] : p % 4 == 2 ?
                      frame[p / 4][15:12] : frame[p / 4][11:8];
    endfunction
    task read_back(input integer words);
        integer k, bad;
        begin
            bad = 0;
            mcu.write(`R_LCD_WRITE, 16'd0);
            for (k = 0; k < words; k = k + 1) begin
                mcu.read(`R_LCD_DATA, got);
                if (got !== frame[k]) bad = bad + 1;
                if (k % 500 == 7) mcu.read(`R_ID0, got);   // reads elsewhere don't move it
            end
            mcu.read(`R_LCD_WRITE, got);
            if (got !== words) bad = bad + 1;     // gate closed, position after the last word read
            if (bad != 0) $display("read-back: %0d of %0d wrong", bad, words);
            errors = errors + bad;
        end
    endtask

    initial begin
        errors = 0;
        seed = 7;
        stalls = 0;
        start = 0;
        stutter = 0;
        waiting = 0;
        if (!$value$plusargs("frame=%s", name)) $fatal(1, "no +frame");
        $readmemh(name, frame);
        if (!$value$plusargs("palette=%s", name)) $fatal(1, "no +palette");
        $readmemh(name, pal);
        if (!$value$plusargs("out=%s", name)) $fatal(1, "no +out");
        out = $fopen(name, "w");
        #100 rst = 0;
        #100;
        for (i = 0; i < 13; i = i + 1) mcu.write(`R_PALETTE + i, pal[i]);
        mcu.write(`R_PALETTE + 13, 16'h1357);     // stock's CD: no pixel value reaches it
        send(19200, 0);
        take(0);
        stutter = 1;
        take(1);
        $fclose(out);

        for (i = 0; i < 50; i = i + 1) mcu.write(`R_LCD_DATA, 16'hFFFF);   // gate at 0: nothing stored
        take(0);
        send(19210, 0);                           // ten words too many: the first rows stay
        take(0);
        send(700, 16'hFFFF);                      // given up after 700 words, then sent again
        send(19200, 0);
        take(0);
        @(negedge clk) start = 1;                 // a start in the middle of a frame
        @(negedge clk) start = 0;
        repeat (1234) @(posedge clk);
        take(0);
        fork                                // the MCU reads the frame, then writes the same one, while it is shown
            begin
                read_back(19200);
                send(19200, 0);
            end
            repeat (6) take(0);
        join
        mcu.gap_ns = 8.4;                         // reads as close and as short as the bus slave allows, beside the
        mcu.read_ns = 115;                        // panel's reads of the store
        bands_done = 0;
        fork
            begin
                read_back(19200);
                bands_done = 1;
            end
            while (!bands_done) take(0);
        join
        mcu.gap_ns = 16.7;
        mcu.read_ns = 141.7;
        mcu.write(`R_LCD_WRITE, 16'd1);           // reads with the gate open stay where they are
        mcu.write(`R_LCD_DATA, frame[0]);
        mcu.read(`R_LCD_DATA, got);
        mcu.read(`R_LCD_WRITE, got);
        if (got !== 16'h8001) errors = errors + 1;
        mcu.write(`R_LCD_WRITE, 16'd0);

        // the composed screen read back: off, a load is not taken; on, bands made as read
        stutter = 1;
        mcu.write(`R_LAYERS, 16'd3);
        mcu.write(`R_TRACE_CTRL, 16'd4);
        take(0);
        mcu.write(`R_SHOT_LOAD, 16'd1);
        take(0);
        mcu.read(`R_SHOT_READY, got);
        if (got !== 16'd0) begin
            $display("read-back: a band taken while off");
            errors = errors + 1;
        end
        mcu.write(`R_SHOT_ON, 16'd1);
        bands_done = 0;
        fork
            begin
                for (b = 0; b < 5; b = b + 1) begin
                    at = b == 4 ? 14117 :              // 14117: row 44 (dotted), x 37
                          (b == 3 ? 39 : b == 2 ? 17 : b) * 1920;
                    mcu.write(`R_SHOT_ADDR0, at[15:0]);
                    mcu.write(`R_SHOT_ADDR1, at[31:16]);
                    mcu.write(`R_SHOT_LOAD, 16'd1);
                    mcu.read(`R_SHOT_READY, got);
                    if (got !== 16'd0) errors = errors + 1;     // the band before is not shown as this one
                    for (k = 0; k < 20000 && got == 16'd0; k = k + 1) mcu.read(`R_SHOT_READY, got);
                    if (got !== 16'd1) begin
                        $display("read-back: band at %0d never ready", at);
                        errors = errors + 1;
                    end
                    bad = 0;
                    for (k = 0; k < 1920; k = k + 1) begin
                        mcu.read(`R_SHOT_DATA, got);
                        if (got !== 16'd0 && got === shown(at + k) && frame_value(at + k) == 0) grid = grid + 1;
                        if (got !== shown(at + k)) begin
                            if (bad < 4) $display("  px %0d: read %h, panel %h", at + k, got, shown(at + k));
                            bad = bad + 1;
                        end
                    end
                    if (bad != 0) $display("read-back: band at %0d: %0d of 1920 pixels wrong", at, bad);
                    errors = errors + bad;
                end
                bands_done = 1;
            end
            while (!bands_done) take(0);
        join
        mcu.write(`R_SHOT_ON, 16'd0);
        if (grid < 40) begin                      // 61 in this picture
            $display("read-back: only %0d graticule pixels in the bands", grid);
            errors = errors + 1;
        end
        // while on, a frame write is dropped (the read-back has the port); a write to LCD_WRITE turns it off
        mcu.write(`R_LCD_WRITE, 16'd1);
        mcu.write(`R_SHOT_ON, 16'd1);
        mcu.write(`R_SHOT_ADDR0, 16'd0);             // the read-back's port at word 0, where the write would go
        mcu.write(`R_SHOT_ADDR1, 16'd0);
        mcu.write(`R_SHOT_LOAD, 16'd1);
        got = 0;
        for (k = 0; k < 100 && got == 16'd0; k = k + 1) mcu.read(`R_SHOT_READY, got);
        mcu.write(`R_LCD_DATA, ~frame[0]);
        mcu.read(`R_SHOT_ON, got);
        if (got !== 16'd1) errors = errors + 1;
        mcu.write(`R_LCD_WRITE, 16'd0);
        mcu.read(`R_SHOT_ON, got);
        if (got !== 16'd0) begin
            $display("read-back: still on after a write to LCD_WRITE");
            errors = errors + 1;
        end
        mcu.read(`R_LCD_DATA, got);
        if (got !== frame[0]) begin
            $display("read-back: a frame write went in while on: %h, not %h", got, frame[0]);
            errors = errors + 1;
        end

        if (stalls < 1000) begin
            $display("FAIL frame: ready dropped only %0d times while stuttering", stalls);
            errors = errors + 1;
        end
        if (waits < 100) begin
            $display("FAIL frame: %0d writes waited for the panel's read", waits);
            errors = errors + 1;
        end
        if (errors == 0) $display("PASS frame (%0d writes waited for the panel's read)", waits);
        else $display("FAIL frame: %0d", errors);
        $finish;
    end
endmodule
