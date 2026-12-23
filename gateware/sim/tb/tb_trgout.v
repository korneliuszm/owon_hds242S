// Trigger out and the generator as the trigger's source, the whole design through the MCU's bus: pulses against the
// triggers the capture takes, their width and delay, inversion, engine 5's codes, the cycle by sample and by phase, the
// source's delay line and refusals, and 1 kHz back on a lock and a reset.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_trgout;
    reg clk10 = 0;
    always #50 clk10 = !clk10;
    wire [7:0]  a;
    wire [15:0] d;
    wire        ne, noe, nwe, comp, off;
    wire [13:0] dac;
    reg  [7:0]  sig = 8'hC0;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_top dut (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe), .adc_a(sig),
                .adc_b(8'd0), .adc_clk_a(), .adc_clk_b(), .adc_route(), .lcd_clk(), .lcd_rgb(), .dac_d(dac),
                .dac_clk(), .gen_off(off), .gen_range(), .gen_offset(), .probe_comp(comp));
    wire clk = dut.clk;
    integer errors = 0, half = 150, t = 0, n = 0;
    always @(posedge clk) begin
        n <= n + 1;
        t <= t + 1 >= half ? 0 : t + 1;
        if (t == 0 && half > 1) sig <= sig ^ 8'h80;         // a square of +-64; half 1: at rest
    end
    task fail(input [8*56-1:0] what);
        begin
            errors = errors + 1;
            if (errors < 20) $display("FAIL trgout: %0s (%0.1f us)", what, $realtime / 1000);
        end
    endtask

    // ---- the triggers a capture takes, real or forced, against what the terminal and the DAC do
    integer taken = 0, autos = 0, due = -1, until_ = -1, rises = 0, width = 125, delay = -1, watch = 0, high = 0;
    integer g_rises = 0;
    reg     inv = 0, comp_d = 0, g_d = 0;
    wire    term = !comp;                                // the terminal: the board inverts E4
    wire    level = term ^ inv, g_hi = dac > 14'h2000;
    always @(posedge clk) begin
        if (dut.core.acq.accept) begin
            if (dut.core.acq.fire || dut.core.acq.force_now) begin
                taken = taken + 1;
                if (n > until_) begin                        // not within the last pulse
                    due = n;
                    until_ = n + (width == 0 ? 1 : width);
                end
            end else autos = autos + 1;
        end
        if (watch != 0) begin
            if (level && !comp_d) begin
                rises = rises + 1;
                if (delay < 0) delay = n - due;
                if (n - due != delay) fail("a pulse at another delay");
                high = 0;
            end
            if (level) high = high + 1;
            if (!level && comp_d && high != (width == 0 ? 1 : width)) fail("a pulse of another width");
            if (g_hi && !g_d) g_rises = g_rises + 1;
        end
        comp_d = level;
        g_d = g_hi;
    end
    task reg_is(input [7:0] i, input [15:0] want, input [8*56-1:0] what);
        reg [15:0] v;
        begin
            mcu.read(i, v);
            if (v !== want) begin
                fail(what);
                $display("  %h reads %h, not %h", i, v, want);
            end
        end
    endtask
    task kilohertz(input [8*56-1:0] what);                  // the terminal's period, over 3 ms
        integer k, up, r0;
        reg     l;
        begin
            {up, r0, l} = {64'd0, comp};
            for (k = 0; k < 375000; k = k + 1) begin
                @(posedge clk);
                up = up + comp;
                r0 = r0 + (comp && !l);
                l = comp;
            end
            if (r0 != 3 || up < 187400 || up > 187600) fail(what);
        end
    endtask
    integer cyc_hi, cyc_up, at0, k, i, c0, trig, dels, r0;
    // over count clocks: the terminal's highs and rises, and its rise after the DAC's through the middle
    task cycle(input integer count);
        reg l, m;
        begin
            repeat (20) @(posedge clk);                     // the write before it has come
            {cyc_hi, cyc_up, l, m} = {64'd0, term, g_hi};
            dels = -1;
            for (k = 0; k < count; k = k + 1) begin
                @(posedge clk);
                cyc_hi = cyc_hi + term;
                if (term && !l) begin
                    cyc_up = cyc_up + 1;
                    at0 = k;
                end
                if (g_hi && !m && cyc_up > 0) dels = k - at0;
                {l, m} = {term, g_hi};
            end
        end
    endtask
    reg [15:0] v;
    integer place [0:3];
    initial begin
        #400000000 $display("FAIL trgout: still running");
        $finish;
    end
    initial begin
        wait (dut.rst === 1'b0);
        repeat (20) @(posedge clk);
        reg_is(`R_TRIG_OUT_WIDTH, 16'd125, "the width's start");
        mcu.write(`R_TRIG_OUT, 16'd1);
        reg_is(`R_TRIG_OUT, 16'd0, "TRIG_OUT written while locked");
        kilohertz("1 kHz while locked");
        mcu.write(`R_UNLOCK, 16'h5A01);
        mcu.write(`R_OPEN, 16'h0010);
        mcu.write(`R_TRIG_OUT, 16'd1);
        reg_is(`R_TRIG_OUT, 16'd1, "TRIG_OUT");
        // Captures that follow by themselves on the square; then Auto's own, which make none; then a forced one
        mcu.write(`R_ACQ_PRE, 16'd16);
        mcu.write(`R_ACQ_POST, 16'd16);
        mcu.write(`R_ACQ_WAIT0, 16'd500);
        mcu.write(`R_ACQ_WAIT1, 16'd0);
        for (i = 0; i < 6; i = i + 1) begin
            width = i == 0 ? 125 : i == 1 ? 1 : i == 2 ? 0 : i == 3 ? 700 : i == 4 ? 40 : 125;
            inv = i == 4;
            mcu.write(`R_TRIG_OUT_WIDTH, width);
            mcu.write(`R_TRIG_OUT, inv ? 16'd5 : 16'd1);
            mcu.write(`R_ACQ_MODE, 16'h0080);
            repeat (800) @(posedge clk);
            {watch, rises, taken} = {32'd1, 64'd0};
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (20000) @(posedge clk);
            mcu.write(`R_ACQ_CMD, 16'd2);
            repeat (800) @(posedge clk);
            if (taken < 50 || (width <= 125 && rises != taken) || (width == 700 && (rises > taken / 2 || rises < 20)))
                fail("pulses against triggers");
            watch = 0;
        end
        half = 1;                                           // no signal
        mcu.write(`R_ACQ_MODE, 16'h0090);
        repeat (300) @(posedge clk);
        {watch, rises, taken, autos} = {32'd1, 96'd0};
        mcu.write(`R_ACQ_CMD, 16'd1);
        repeat (20000) @(posedge clk);
        mcu.write(`R_ACQ_CMD, 16'd2);
        repeat (300) @(posedge clk);
        if (autos < 20 || taken != 0 || rises != 0) fail("a pulse for Auto's own trigger");
        mcu.write(`R_ACQ_MODE, 16'h0000);
        mcu.write(`R_ACQ_CMD, 16'd1);
        repeat (300) @(posedge clk);
        mcu.write(`R_ACQ_CMD, 16'd4);
        repeat (300) @(posedge clk);
        if (taken != 1 || rises != 1) fail("no pulse for Force");
        // Gen Out, engine 5: at the pulse's level while on, at 2000 while off
        mcu.write(`R_GEN_AMP, 16'h8000);
        mcu.write(`R_GEN_ENGINE, 16'd5);
        g_rises = 0;
        half = 150;
        mcu.write(`R_ACQ_MODE, 16'h0080);
        mcu.write(`R_ACQ_CMD, 16'd1);
        repeat (3000) @(posedge clk);
        if (g_rises != 0 || dac !== 14'h2000) fail("the DAC moved while the generator was off");
        mcu.write(`R_GEN_ON, 16'd1);
        mcu.write(`R_GEN_OFF, 16'd0);
        repeat (40) @(posedge clk);
        {g_rises, rises} = 64'd0;
        repeat (20000) @(posedge clk) if (dac !== 14'h0FFF && dac !== 14'h2FFE && dac !== 14'h2FFF) fail("engine 5's code");
        if (g_rises < 50 || g_rises - rises > 1 || rises - g_rises > 1) fail("Gen Out's pulses");
        watch = 0;
        mcu.write(`R_ACQ_CMD, 16'd2);
        // The cycle: a table that rises through its middle at three quarters; 256 clocks a period
        mcu.write(`R_GEN_ON, 16'd0);
        mcu.write(`R_GEN_TABLE_RST, 16'd1);
        for (i = 0; i < 8192; i = i + 1) mcu.write(`R_GEN_TABLE, i >= 6144 ? 16'h3000 : 16'h1000);
        mcu.write(`R_GEN_ENGINE, 16'd0);
        mcu.write(`R_GEN_AMP, 16'hFFFF);
        mcu.write(`R_GEN_STEP0, 16'd0);
        mcu.write(`R_GEN_STEP1, 16'd0);
        mcu.write(`R_GEN_STEP2, 16'h0100);
        mcu.write(`R_TRIG_OUT, 16'd2);
        cycle(2000);
        if (cyc_hi != 0) fail("a cycle with the generator off");
        mcu.write(`R_GEN_ON, 16'd1);
        repeat (40) @(posedge clk);
        cycle(2560);
        if (cyc_up != 10 || cyc_hi != 640 || dels < 0 || dels > 6) fail("the cycle by the sample");
        mcu.write(`R_TRIG_OUT, 16'd6);
        cycle(2560);
        if (cyc_hi != 1920) fail("the cycle inverted");
        mcu.write(`R_TRIG_OUT, 16'd10);
        cycle(2560);
        if (cyc_up != 10 || cyc_hi != 1280) fail("the cycle by the phase");
        // The generator as the source: each trigger a whole number of periods from the last, TRG_GEN_DELAY moving it
        mcu.write(`R_TRIG_OUT, 16'd0);
        half = 1;
        mcu.write(`R_TRG_LEVEL, 16'd0);
        for (i = 0; i < 4; i = i + 1) begin
            mcu.write(`R_TRG_GEN_DELAY, i == 0 ? 0 : i == 1 ? 1 : i == 2 ? 63 : 0);
            mcu.write(`R_TRG_MODE, i == 3 ? 16'd9 : 16'd8);          // falling, the last
            mcu.write(`R_ACQ_MODE, 16'h0000);
            place[i] = -1;
            for (k = 0; k < 5; k = k + 1) begin
                mcu.write(`R_ACQ_CMD, 16'd1);
                trig = 0;
                for (r0 = 0; r0 < 3000 && !trig; r0 = r0 + 1) begin
                    @(negedge clk);
                    if (dut.core.acq.accept) trig = 1;
                end
                if (!trig) fail("no trigger by the generator");
                c0 = (dut.core.dds.p[47:40] + 256) % 256;
                if (place[i] >= 0 && place[i] != c0) fail("triggers at two phases");
                place[i] = c0;
                repeat (100) @(posedge clk);
            end
        end
        if ((place[1] - place[0] + 256) % 256 != 1 || (place[2] - place[0] + 256) % 256 != 63) fail("the delay line");
        if ((place[3] - place[0] + 256) % 256 != 64) fail("the falling edge");     // a quarter period later
        reg_is(`R_TRG_GEN_DELAY, 16'd0, "TRG_GEN_DELAY");
        for (i = 0; i < 4; i = i + 1) begin                 // Nth edge taken; pulse, timeout and AC refused
            mcu.write(`R_TRG_MODE, i == 0 ? 16'h0068 : i == 1 ? 16'h0018 : i == 2 ? 16'h0058 : 16'h0408);
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (8) @(posedge clk);
            mcu.read(`R_ACQ_STATUS, v);
            if (v[5] !== (i != 0)) fail("the source with another kind");
        end
        mcu.write(`R_TRG_MODE, 16'd0);
        // A lock, then a reset: 1 kHz, the DAC at rest
        for (i = 0; i < 2; i = i + 1) begin
            mcu.write(`R_UNLOCK, 16'h5A01);
            mcu.write(`R_TRIG_OUT_WIDTH, 16'd9);
            mcu.write(`R_TRIG_OUT, 16'd5);
            repeat (20) @(posedge clk);
            if (term !== 1'b1) fail("the terminal before the lock");
            if (i == 0) mcu.write(`R_UNLOCK, 16'd0);
            else begin
                mcu.write(`R_RESET_KEY, 16'hFA17);
                repeat (10) @(posedge clk);
                wait (dut.rst === 1'b0);
            end
            repeat (20) @(posedge clk);
            if (dac !== 14'h2000 || off !== 1'b1) fail("the generator after a lock or a reset");
            reg_is(`R_TRIG_OUT, 16'd0, "TRIG_OUT after a lock or a reset");
            reg_is(`R_TRIG_OUT_WIDTH, 16'd125, "the width after a lock or a reset");
            kilohertz("1 kHz after a lock or a reset");
        end
        if (errors == 0) $display("PASS trgout (a pulse %0d clocks after the trigger is taken)", delay);
        $finish;
    end
endmodule
