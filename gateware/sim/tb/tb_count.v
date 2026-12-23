// ACQ_COUNT through the pads at the MCU's bus timing, in roll at one word a clock: no torn pair, no stale count.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_count;
    reg clk10 = 0;
    always #50 clk10 = !clk10;
    wire [7:0]  a;
    wire [15:0] d;
    wire        ne, noe, nwe;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_top dut (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe),
                .adc_a(8'd0), .adc_b(8'd0));
    `define W dut.core.acq.written
    integer k, torn, stale, n, mode, late, errors;
    reg [15:0] lo, hi, x;
    reg [31:0] v, w0, w1, worst;
    real between;
    task pair;                      // the count as the doc says to read it, and the true count before and after
        begin
            w0 = `W;
            mcu.read(`R_ACQ_COUNT0, lo);
            w1 = `W;
            if (between > 0) #(between);
            if ($urandom % 4 == 0) mcu.read(`R_ACQ_STATUS, x);     // another read between: 1F keeps the pair's
            mcu.read(`R_ACQ_COUNT1, hi);
            v = {hi, lo};
            mcu.read(`R_ACQ_COUNT1, x);
            if (x !== hi) begin
                $display("FAIL count: 1F read %h, then %h", hi, x);
                errors = errors + 1;
            end
        end
    endtask
    task roll;
        begin
            mcu.write(`R_ACQ_CMD, 16'd2);
            mcu.write(`R_ACQ_MODE, 16'h0040);
            mcu.write(`R_ACQ_DIV0, 16'd1);
            mcu.write(`R_ACQ_DIV1, 16'd0);
            mcu.write(`R_ACQ_CMD, 16'd1);
        end
    endtask
    task wraps(input integer count);    // pairs read around 16-bit wraps of the count
        begin
            torn = 0;
            for (k = 0; k < count; k = k + 1) begin
                @(posedge dut.clk) #1 `W = {k[15:0] + 16'd1, 16'h0000} - 32'd1 - ($urandom % 56);
                #($urandom % 100 * 0.1);
                between = ($urandom % 4 == 0) ? $urandom % 300 * 0.1 : 0;
                if ($urandom % 3 == 0) mcu.read(`R_ACQ_STATUS, x);      // another read straight before
                pair;
                if (v - (w0 - 32'd4) > `W - (w0 - 32'd4)) begin
                    torn = torn + 1;
                    if (torn < 4) $display("  torn: read %h, the count was %h before the low half's read, %h after it",
                                           v, w0, w1);
                end
            end
        end
    endtask
    initial begin
        wait (dut.rst === 1'b0);
        #100;
        errors = 0;
        if (!$value$plusargs("mode=%d", mode)) mode = 1;
        mcu.noe_with_ne = mode[0];
        roll;
        // 1: the firmware's timing, the address garbage between accesses
        wraps(1000);
        errors = errors + torn;
        mcu.gap_ns = 10.0;
        wraps(1000);
        errors = errors + torn;
        mcu.gap_ns = 16.7;
        mcu.rest = 1;
        wraps(1000);
        errors = errors + torn;
        // 2: the low half read twice, the address resting on it between
        for (n = 0; n < 2; n = n + 1) begin
            mcu.rest = n == 0;
            worst = 0;
            for (k = 0; k < 20; k = k + 1) begin
                mcu.read(`R_ACQ_STATUS, x);
                mcu.read(`R_ACQ_COUNT0, lo);
                #100000;
                w0 = `W;
                mcu.read(`R_ACQ_COUNT0, hi);
                x = w0[15:0] - hi;                // behind the count at the read's start; negative: ahead of it
                if ($signed(x) > $signed(worst[15:0])) worst = {16'd0, x};
            end
            if ($signed(worst[15:0]) > 0) begin       // the count at the read's start or later
                $display("FAIL count: COUNT0 read again, address %0s, %0d words behind", n == 0 ? "resting" : "moving",
                         worst);
                errors = errors + 1;
            end
        end
        // 3: the high half alone after a new start
        mcu.rest = 0;
        @(posedge dut.clk) #1 `W = 32'h0123FFF0;
        pair;
        roll;
        mcu.read(`R_ACQ_COUNT1, hi);
        if (hi !== 16'd0) begin
            $display("FAIL count: COUNT1 alone after a start read %h", hi);
            errors = errors + 1;
        end
        // 4: a start, then the count at once: is it the last run's?
        for (late = 0; late < 3; late = late + 1) begin
            mcu.rest = late != 0;
            mcu.gap_ns = late == 2 ? 9.0 : 16.7;     // 9 ns, hold 0: the start lands in the read
            mcu.hold_ns = late == 2 ? 0.0 : 7.3;
            stale = 0;
            for (k = 0; k < 1000; k = k + 1) begin
                #($urandom % 100 * 0.1);
                @(posedge dut.clk) #1 `W = 32'h00054321;
                #($urandom % 100 * 0.1);
                mcu.write(`R_ACQ_CMD, 16'd1);
                pair;
                if (v !== 32'd0) begin
                    stale = stale + 1;
                    if (stale < 3) $display("  after a start the count read %h", v);
                end
            end
            errors = errors + stale;
        end
        if (errors == 0) $display("PASS count");
        else $display("FAIL count: %0d errors", errors);
        $finish;
    end
    initial begin
        #400000000;
        $display("FAIL count: no end");
        $finish;
    end
endmodule
