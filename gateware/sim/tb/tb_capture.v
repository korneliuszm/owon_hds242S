// A capture as the firmware will do it, through the pads at the MCU's bus timing: the lock on the ADC's clock, the full
// 32K words, the test pattern, a trigger delay, and a 250 MS/s ramp through the ADC's model.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_capture;
    reg clk10;
    initial clk10 = 0;
    always #50 clk10 = !clk10;
    wire [7:0]  a, adc_a, adc_b;
    wire [15:0] d, px_rgb;
    wire        ne, noe, nwe, px_strobe, adc_clk_a, adc_clk_b;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_top dut (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe), .adc_a(adc_a),
                .adc_b(adc_b), .adc_clk_a(adc_clk_a), .adc_clk_b(adc_clk_b), .adc_route(), .fe_att(), .fe_gain(),
                .fe_dc(), .fe_bwl(),
                .fe_pos(), .lcd_clk(px_strobe), .lcd_rgb(px_rgb));

    // The input rises by one code every 4 ns, as a clean 250 MS/s converter would show it
    reg [7:0] ramp;
    initial ramp = 0;
    always #4 ramp = ramp + 8'd1;
    adc_mxt2088 adc (.clk_a(adc_clk_a), .clk_b(adc_clk_b), .in_a(ramp), .in_b(ramp), .d_a(adc_a), .d_b(adc_b));
    integer clocks_a;
    always @(posedge adc_clk_a) clocks_a = clocks_a + 1;

    integer    errors, i, tries, jumps, k;
    reg [15:0] v, w, prev;
    task expect_reg(input [7:0] idx, input [15:0] want);
        begin
            mcu.read(idx, v);
            if (v !== want) begin
                errors = errors + 1;
                $display("register %h: %h, expected %h", idx, v, want);
            end
        end
    endtask
    task capture(input [15:0] mode, input [15:0] div, input [15:0] pre, input [15:0] post);
        begin
            mcu.write(`R_ACQ_MODE, mode);
            mcu.write(`R_ACQ_DIV0, div);
            mcu.write(`R_ACQ_PRE, pre);
            mcu.write(`R_ACQ_POST, post);
            mcu.write(`R_ACQ_CMD, 16'd1);
            v = 0;
            for (tries = 0; !v[3] && tries < 20000; tries = tries + 1) mcu.read(`R_ACQ_STATUS, v);
            if (v !== 16'h001D) begin
                errors = errors + 1;
                $display("status %h after a capture", v);
            end
        end
    endtask

    initial begin
        errors = 0;
        jumps = 0;
        clocks_a = 0;
        wait (dut.rst === 1'b0);
        #100;
        // Settings read back as written
        expect_reg(`R_ACQ_POST, 16'h8000);
        for (i = `R_ACQ_MODE; i <= `R_ACQ_WAIT1; i = i + 1) mcu.write(i, 16'hA500 + i);
        expect_reg(`R_ACQ_MODE, 16'h0111);
        expect_reg(`R_ACQ_DIV0, 16'hA512);
        expect_reg(`R_ACQ_DIV1, 16'h0013);
        expect_reg(`R_ACQ_PRE, 16'hA514);
        expect_reg(`R_ACQ_POST, 16'hA515);
        expect_reg(`R_ACQ_WAIT0, 16'hA516);
        expect_reg(`R_ACQ_WAIT1, 16'hA517);
        expect_reg(`R_ACQ_DELAY0, 16'h0000);
        mcu.write(`R_ACQ_DELAY0, 16'hFFFF);
        mcu.write(`R_ACQ_DELAY1, 16'hA5FF);
        expect_reg(`R_ACQ_DELAY0, 16'hFFFF);
        expect_reg(`R_ACQ_DELAY1, 16'h00FF);
        mcu.write(`R_ACQ_DELAY0, 16'h0000);
        mcu.write(`R_ACQ_DELAY1, 16'h0000);
        mcu.write(`R_ACQ_DIV1, 16'h0000);
        mcu.write(`R_TRG_MODE, 16'h0007);
        mcu.write(`R_TRG_LEVEL, 16'h0080);
        expect_reg(`R_TRG_MODE, 16'h0007);
        expect_reg(`R_TRG_LEVEL, 16'hFF80);
        expect_reg(`R_TRG_HYST, 16'h000C);
        mcu.write(`R_TRG_MODE, 16'h1A65);         // every trigger register reads back what was written
        expect_reg(`R_TRG_MODE, 16'h1A65);
        mcu.write(`R_TRG_LEVEL2, 16'h00F0);
        expect_reg(`R_TRG_LEVEL2, 16'hFFF0);
        mcu.write(`R_TRG_COND, 16'h0003);
        expect_reg(`R_TRG_COND, 16'h0003);
        mcu.write(`R_TRG_T1_0, 16'h1234);
        mcu.write(`R_TRG_T1_1, 16'h5678);
        mcu.write(`R_TRG_T2_0, 16'h9ABC);
        mcu.write(`R_TRG_T2_1, 16'hDEF0);
        mcu.write(`R_TRG_HOLD0, 16'h2468);
        mcu.write(`R_TRG_HOLD1, 16'h1357);
        mcu.write(`R_TRG_COUNT, 16'hFFFF);
        mcu.write(`R_ACQ_SHIFT, 16'h0015);
        expect_reg(`R_TRG_T1_0, 16'h1234);
        expect_reg(`R_TRG_T1_1, 16'h5678);
        expect_reg(`R_TRG_T2_0, 16'h9ABC);
        expect_reg(`R_TRG_T2_1, 16'hDEF0);
        expect_reg(`R_TRG_HOLD0, 16'h2468);
        expect_reg(`R_TRG_HOLD1, 16'h1357);
        expect_reg(`R_TRG_COUNT, 16'hFFFF);
        expect_reg(`R_ACQ_SHIFT, 16'h0015);
        expect_reg(`R_ACQ_COUNT0, 16'h0000);
        mcu.write(`R_TRG_MODE, 16'h0007);
        mcu.write(`R_TRG_LEVEL2, 16'h0000);
        mcu.write(`R_TRG_COND, 16'h0000);
        mcu.write(`R_TRG_T1_0, 16'h0000);
        mcu.write(`R_TRG_T1_1, 16'h0000);
        mcu.write(`R_TRG_T2_0, 16'h0000);
        mcu.write(`R_TRG_T2_1, 16'h0000);
        mcu.write(`R_TRG_HOLD0, 16'h0000);
        mcu.write(`R_TRG_HOLD1, 16'h0000);
        mcu.write(`R_TRG_COUNT, 16'h0001);
        mcu.write(`R_ACQ_SHIFT, 16'h0000);

        // The ADC gets no clock before the lock is open
        mcu.write(`R_ADC_CLOCK, 16'h0003);
        expect_reg(`R_ADC_CLOCK, 16'h0000);
        #1000 if (clocks_a != 0 || adc_clk_b !== 1'b0) errors = errors + 1;

        // The test pattern is a clock counter: 32K words, each 3 more than the last, at the bus's full pace
        mcu.write(`R_ADC_DATA, 16'h0002);
        mcu.write(`R_TRG_MODE, 16'h0000);
        mcu.write(`R_TRG_LEVEL, 16'h0000);
        capture(16'h0000, 16'd3, 16'h4000, 16'h4000);
        mcu.write(`R_RD_POS, 16'd0);
        mcu.read(`R_RD_DATA, prev);
        for (i = 1; i < 32768; i = i + 1) begin
            mcu.read(`R_RD_DATA, v);
            if (v !== prev + 16'd3) begin
                errors = errors + 1;
                if (errors < 10) $display("word %0d: %h after %h", i, v, prev);
            end
            prev = v;
            if (i == 16'h4000) begin                // the trigger's word: lane a passed 0 within its 3 clocks
                mcu.read(`R_ACQ_SUB0, w);
                if (v[7:0] + w[7:0] !== 8'd0) begin
                    errors = errors + 1;
                    $display("trigger: word %h, %0d clocks on", v, w);
                end
            end
        end
        expect_reg(`R_RD_POS, 16'h0000);            // 32,768 reads went once around
        mcu.write(`R_RD_POS, 16'd1234);             // and from any place, also the last word back to the first
        mcu.read(`R_RD_DATA, v);
        mcu.write(`R_RD_POS, 16'd1233);
        mcu.read(`R_RD_DATA, w);
        if (v !== w + 16'd3) begin
            errors = errors + 1;
            $display("word 1234 %h, 1233 %h", v, w);
        end
        expect_reg(`R_RD_DATA, v);
        expect_reg(`R_RD_POS, 16'd1235);
        mcu.write(`R_RD_POS, 16'd0);
        mcu.read(`R_RD_DATA, w);
        for (i = 0; i < 2000; i = i + 1) begin      // a read straight after its position, whatever the clocks' phase
            prev = $random & 16'h7FFE;
            mcu.write(`R_RD_POS, prev);
            mcu.read(`R_RD_DATA, v);
            if (v !== w + 16'd3 * prev) jumps = jumps + 1;
            mcu.read(`R_RD_DATA, v);
            if (v !== w + 16'd3 * prev + 16'd3) jumps = jumps + 1;
        end
        if (jumps != 0) $display("reads after a new position wrong: %0d", jumps);
        errors = errors + jumps;

        // A delay: the trigger's word is number PRE - DELAY of the record, inside it or (DELAY past 2^16) before it
        for (k = 0; k < 2; k = k + 1) begin
            mcu.write(`R_ACQ_DELAY0, k ? 16'h0005 : 16'h0040);
            mcu.write(`R_ACQ_DELAY1, k ? 16'h0001 : 16'h0000);
            capture(16'h0000, 16'd3, k ? 16'h0000 : 16'h0100, 16'h0100);
            mcu.read(`R_ACQ_SUB0, w);
            mcu.write(`R_RD_POS, 16'd0);
            mcu.read(`R_RD_DATA, prev);
            for (i = 1; i < (k ? 16'h0100 : 16'h0200); i = i + 1) begin
                mcu.read(`R_RD_DATA, v);
                if (v !== prev + 16'd3) errors = errors + 1;
                if (!k && i == 16'h00C0 && v[7:0] + w[7:0] !== 8'd0) begin
                    errors = errors + 1;
                    $display("delay 40: word C0 %h, %0d clocks on", v, w);
                end
                prev = v;
            end
            mcu.write(`R_RD_POS, 16'd0);
            mcu.read(`R_RD_DATA, v);
            if (k && v[7:0] !== 8'h0F - w[7:0]) begin       // 0x10005 words of 3 clocks after the trigger's
                errors = errors + 1;
                $display("delay 10005: first word %h, the trigger %0d clocks into its own", v, w);
            end
        end
        mcu.write(`R_ACQ_DELAY0, 16'h0000);
        mcu.write(`R_ACQ_DELAY1, 16'h0000);

        // 250 MS/s: 1,000 words of the ramp, two samples in each, without a step anywhere
        mcu.write(`R_ADC_DATA, 16'h0000);
        mcu.write(`R_UNLOCK, 16'h5A01);
        mcu.write(`R_OPEN, 16'h0002);
        mcu.write(`R_ADC_CLOCK, 16'h0003);
        #1000;
        if (clocks_a < 100) begin
            errors = errors + 1;
            $display("ADC clock: %0d edges", clocks_a);
        end
        capture(16'h0002, 16'd1, 16'd500, 16'd500);
        mcu.write(`R_RD_POS, 16'd0);
        mcu.read(`R_RD_DATA, v);
        for (i = 0; i < 999; i = i + 1) begin
            w = v;
            mcu.read(`R_RD_DATA, v);
            if (w[15:8] !== w[7:0] + 8'd1 || v[7:0] !== w[15:8] + 8'd1) begin
                errors = errors + 1;
                if (errors < 10) $display("ramp word %0d: %h then %h", i, w, v);
            end
            if (i == 499) begin                      // v is the trigger's word: 0 is in it, in the lane told
                mcu.read(`R_ACQ_FRAC, w);
                if (w[7:0] !== 8'h00 || (w[8] ? v[15:8] : v[7:0]) !== 8'h00) begin
                    errors = errors + 1;
                    $display("trigger in lane b %0d, %0d/256 back, word %h", w[8], w[7:0], v);
                end
            end
        end
        mcu.read(`R_ADC_LIVE, v);
        if (v[15:8] !== v[7:0] + 8'd1) begin
            errors = errors + 1;
            $display("live %h", v);
        end

        // Locking stops the clocks; late stays, as it may change only with them off
        mcu.write(`R_UNLOCK, 16'h0000);
        expect_reg(`R_ADC_CLOCK, 16'h0002);
        clocks_a = 0;
        #1000 if (clocks_a != 0 || adc_clk_b !== 1'b0) errors = errors + 1;

        if (errors == 0) $display("PASS capture");
        else $display("FAIL capture: %0d", errors);
        $finish;
    end
endmodule
