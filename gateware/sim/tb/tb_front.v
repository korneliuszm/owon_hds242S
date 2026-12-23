// The front end at its balls, through the MCU's bus: stock's ten ranges on both channels, the position's duty, and when
// the lines may move: not while shut, not without a clock, and the attenuators never with lock, reset or too soon.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_front;
    reg clk10, stop;
    initial {clk10, stop} = 2'b00;
    always #50 if (!stop) clk10 = !clk10;
    wire [7:0]  a;
    wire [15:0] d;
    wire        ne, noe, nwe;
    wire [1:0]  att, dc, bwl, pos;
    wire [5:0]  gain;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_top dut (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe), .adc_a(8'd0),
                .adc_b(8'd0), .adc_clk_a(), .adc_clk_b(), .adc_route(), .fe_att(att), .fe_gain(gain), .fe_dc(dc),
                .fe_bwl(bwl),
                .fe_pos(pos), .lcd_clk(), .lcd_rgb());
    localparam REST = 12500;                        // 100 us here, 100 ms in the design
    defparam dut.core.front.REST_CLKS = REST;

    integer errors, moves, i, n, h1, h2;
    realtime moved, shortest;
    initial begin
        moves = 0;
        moved = 0;
        shortest = 1e9;
    end
    always @(att) if ($realtime > 0) begin
        if (moves > 0 && $realtime - moved < shortest) shortest = $realtime - moved;
        moves = moves + 1;
        moved = $realtime;
    end
    reg [15:0] v;
    task check(input ok, input [8*40-1:0] what);
        if (ok !== 1'b1) begin
            errors = errors + 1;
            $display("%0s: att %b gain %b dc %b bwl %b pos %b at %0.1f us", what, att, gain, dc, bwl, pos,
                     $realtime / 1000);
        end
    endtask
    task settle;                                    // until the request is on the lines
        begin
            v = 16'h0100;
            for (n = 0; v[8] && n < 2000; n = n + 1) mcu.read(`R_FE_ATT, v);
            check(!v[8], "attenuator still waiting");
        end
    endtask
    function [2:0] code(input integer r);           // src/scope.c ranges[], 10 mV to 10 V
        case (r)
            0, 5: code = 3;
            1, 6: code = 0;
            2: code = 2;
            7: code = 1;
            3, 8: code = 6;
            default: code = 4;
        endcase
    endfunction
    task range(input integer r1, input integer r2);
        begin
            mcu.write(`R_FE_ATT, {6'd0, 2'b11, 6'd0, r2 >= 5, r1 >= 5});
            mcu.write(`R_FE_LINES, {2'b00, 4'b0001, 2'b00, code(r2), code(r1)});
            settle;
            #50 check(att === {r2 >= 5, r1 >= 5} && gain === {code(r2), code(r1)} && dc === 2'b01, "range");
        end
    endtask
    task duty(input [15:0] p1, input [15:0] p2);
        begin
            mcu.write(`R_FE_POS1, p1);
            mcu.write(`R_FE_POS2, p2);
            repeat (30000) @(posedge dut.clk);      // the old value's period ends
            h1 = 0;
            h2 = 0;
            repeat (30000) @(negedge dut.clk) begin
                h1 = h1 + pos[0];
                h2 = h2 + pos[1];
            end
            check(h1 == (p1 > 30000 ? 30000 : p1) && h2 == (p2 > 30000 ? 30000 : p2), "position duty");
        end
    endtask
    wire shut = gain === 6'd0 && dc === 2'b00 && bwl === 2'b00 && pos === 2'b00;

    initial begin
        errors = 0;
        #1 check(shut && att === 2'b00, "from configuration on");
        stop = 1;                                   // a board without its clock
        #20000 check(shut && att === 2'b00, "no clock");
        stop = 0;
        wait (dut.rst === 1'b0);
        #100;
        mcu.write(`R_FE_LINES, 16'h3FFF);           // locked, then unlocked with no group open
        mcu.write(`R_FE_ATT, 16'h0303);
        mcu.write(`R_UNLOCK, 16'h5A01);
        mcu.write(`R_FE_LINES, 16'h3FFF);
        mcu.write(`R_FE_POS1, 16'h7FFF);
        mcu.write(`R_FE_ATT, 16'h0303);
        #200000 check(shut && att === 2'b00, "shut");
        mcu.read(`R_FE_LINES, v);
        check(v === 16'd0, "a write while shut");
        mcu.write(`R_OPEN, 16'h0004);
        mcu.write(`R_FE_LINES, 16'h3500);
        mcu.write(`R_FE_ATT, 16'h0303);
        #200000 check(dc === 2'b11 && bwl === 2'b11 && att === 2'b00, "the attenuators' own group");
        mcu.write(`R_OPEN, 16'h000C);
        mcu.read(`R_OPEN, v);
        check(v === 16'h000C, "OPEN reads");

        for (i = 0; i < 100; i = i + 1) if (i % 7 == 0 || i % 10 == i / 10) range(i % 10, i / 10);
        duty(16'h3AA3, 16'h3E7B);                   // the unit's own positions
        duty(16'd0, 16'd30000);
        duty(16'd1, 16'hFFFF);

        // Attenuators: one channel alone, no write without its select bit, and the latest of many requests after a rest
        range(6, 3);
        #200000 mcu.write(`R_FE_ATT, 16'h0202);
        settle;
        check(att === 2'b11, "CH2 alone");
        mcu.write(`R_FE_ATT, 16'h0000);
        #200000 check(att === 2'b11, "no channel selected");
        n = moves;
        for (i = 0; i < 51; i = i + 1) mcu.write(`R_FE_ATT, {6'd0, 2'b01, 7'd0, i[0]});
        #300000 check(att === 2'b10 && moves - n <= 5, "many requests");

        // Shut again: the others go safe at once, the attenuators stay, and a waiting request is dropped
        mcu.write(`R_FE_ATT, 16'h0101);
        settle;
        mcu.write(`R_FE_ATT, 16'h0300);             // both to 0: waits for the rest
        n = moves;
        mcu.write(`R_UNLOCK, 16'd0);
        #50 check(shut && att === 2'b11, "locked");
        #300000 check(att === 2'b11 && moves == n, "a request outlived the lock");
        mcu.write(`R_UNLOCK, 16'h5A01);
        mcu.read(`R_OPEN, v);
        check(v === 16'd0, "open after a new unlock");
        mcu.write(`R_OPEN, 16'h000C);
        mcu.write(`R_FE_LINES, 16'h3FFF);
        mcu.write(`R_FE_POS1, 16'hFFFF);
        #300000 check(gain === 6'h3F && pos[0] === 1'b1 && att === 2'b11, "open again");

        // The clock goes away in mid-run: safe without one, and reset afterwards moves no attenuator
        stop = 1;
        #5000 check(shut && att === 2'b11, "clock lost");
        stop = 0;
        wait (dut.lock === 1'b1);
        wait (dut.rst === 1'b0);
        #300000 check(shut && att === 2'b11 && moves == n, "after the clock came back");
        check(shortest > REST * 8.0 - 10, "two changes too close");
        if (errors == 0)
            $display("PASS front (%0d attenuator changes, at least %0.1f us apart)", moves, shortest / 1000);
        else $display("FAIL front: %0d", errors);
        $finish;
    end
endmodule
