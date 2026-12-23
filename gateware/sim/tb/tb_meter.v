// The meter's lines at their balls: T13 stock's 1,204 clocks high and 1,111 low while METER's bit 0 is 1, clock for
// clock by the counter's phase whenever the bit is written, low otherwise and while the PLL's lock is lost; T14 METER's
// bit 1, written as meter.c writes it with no unlock, held through a lost lock and our reset; both low at the start.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_meter;
    reg clk10, stop;
    initial {clk10, stop} = 2'b00;
    always #50 if (!stop) clk10 = !clk10;
    wire [7:0]  a;
    wire [15:0] d;
    wire        ne, noe, nwe;
    wire [1:0]  meter;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_top dut (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe), .adc_a(8'd0),
                .adc_b(8'd0), .lcd_clk(), .lcd_rgb(), .meter(meter));

    // T13 after the k-th clock, its gate on: high while (k - 1) modulo 2,315 is below 1,204, stock's traced counter.
    // gate: METER's bit 0 as written; not judged for 10 clocks after it changes or the lock returns
    integer errors, k, wrong, highs, lows, run, unsure;
    reg     was, gate;
    initial {k, wrong, highs, lows, run, unsure, was, gate} = 0;
    always @(posedge dut.clk) k = k + 1;
    always @(negedge dut.lock) #1 if (meter[0] !== 1'b0) begin
        wrong = wrong + 1;
        $display("T13 high without the lock");
    end
    always @(posedge dut.lock) unsure = 10;
    always @(negedge dut.clk) if (unsure > 0) begin
        unsure = unsure - 1;
        {run, was} = 0;
    end else if (k > 0) begin
        if (meter[0] !== (dut.lock === 1'b1 && gate && (k - 1) % 2315 < 1204)) begin
            if (wrong < 5) $display("T13 %b after clock %0d, gate %b", meter[0], k, gate);
            wrong = wrong + 1;
        end
        if (meter[0] !== was) begin                // whole runs seen, for the report
            if (was) highs = highs + (run == 1204);
            else lows = lows + (run == 1111);
            run = 0;
        end
        run = run + 1;
        was = meter[0];
    end

    reg [15:0] v;
    integer    i;
    task check(input ok, input [8*40-1:0] what);
        if (ok !== 1'b1) begin
            errors = errors + 1;
            $display("%0s: meter %b at %0.1f us", what, meter, $realtime / 1000);
        end
    endtask
    task aa(input [15:0] w, input [1:0] want);      // meter.c's write_aa, then the line and the read-back
        begin
            if (gate !== want[0]) unsure = 1000;        // through the write, then 10 clocks
            mcu.write(`R_METER, w);
            gate = want[0];
            unsure = unsure > 0 ? 10 : 0;
            #20 check(meter[1] === want[1], "T14 after a write");
            mcu.read(`R_METER, v);
            check(v === {14'd0, want}, "METER read back");
        end
    endtask

    initial begin
        errors = 0;
        #1 check(meter === 2'b00, "from configuration on");
        stop = 1;                                   // no clock yet: both stay low
        #20000 check(meter === 2'b00 && k == 0, "no clock");
        stop = 0;
        wait (dut.rst === 1'b0);
        #100000;                                    // T13 low: U15's drive is off until METER's bit 0
        // meter.c under ours, never unlocking: off at boot, U15 on, a pattern's bits, U15 off, the next pattern
        mcu.read(`R_METER, v);
        check(v === 16'd0 && meter[1] === 1'b0, "METER's start");
        aa(16'd0, 2'd0);
        aa(16'd1, 2'd1);
        aa(16'd3, 2'd3);
        aa(16'd2, 2'd2);
        aa(16'd1, 2'd1);
        aa(16'hFFFE, 2'd2);                         // the rest of the word is dropped
        mcu.write(`R_BUZZER, 16'd1);                // a neighbour's write moves nothing
        mcu.write(8'hA9, 16'hFFFF);
        mcu.read(`R_METER, v);
        check(v === 16'd2 && meter[1] === 1'b1, "another index");
        mcu.write(`R_BUZZER, 16'd0);
        // The lock and our reset: METER and T14 hold, as stock's pad register, and meter.c's copy stays true
        mcu.write(`R_UNLOCK, 16'h5A01);
        mcu.write(`R_OPEN, 16'h001E);
        mcu.write(`R_UNLOCK, 16'd0);
        #100 check(meter[1] === 1'b1, "the lock");
        stop = 1;                                   // the reference goes: the PLL's lock, then our reset
        wait (dut.rst === 1'b1);
        #20000 check(meter[1] === 1'b1, "in our reset");
        stop = 0;
        wait (dut.rst === 1'b0);
        #100 mcu.read(`R_METER, v);
        check(v === 16'd2 && meter[1] === 1'b1, "after our reset");
        // U15 on and off (meter.c keeps bit 1) from every part of the period: the counter's phase, never the write's
        for (i = 0; i < 40; i = i + 1) begin
            aa(i % 4 < 2 ? 16'd1 : 16'd3, i % 4 < 2 ? 2'd1 : 2'd3);
            #(40000 + 1237 * i);
            aa(i % 4 < 2 ? 16'd0 : 16'd2, i % 4 < 2 ? 2'd0 : 2'd2);
            #(3000 + 911 * i);
        end
        aa(16'd1, 2'd1);                            // on over a lost lock: low meanwhile, then on again by itself
        #200000 stop = 1;
        wait (dut.lock === 1'b0);
        #50000 check(meter === 2'b00, "T13 without the lock");
        stop = 0;
        wait (dut.rst === 1'b0);
        #200000 mcu.read(`R_METER, v);
        check(v === 16'd1, "METER after the lost lock");
        check(wrong == 0, "T13 not clock for clock as stock's");
        check(highs >= 100 && lows >= 100, "whole runs of T13");
        if (errors == 0)
            $display("PASS meter (T13: %0d clocks, %0d high runs of 1204, %0d low of 1111)", k, highs, lows);
        else $display("FAIL meter: %0d", errors);
        $finish;
    end
endmodule
