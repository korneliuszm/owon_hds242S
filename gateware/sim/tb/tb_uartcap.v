// Serial triggers in the whole design, through the MCU's bus: refused setups, the byte a capture triggers on in traffic
// without a pause, its place, singles and repeated captures, and serial after another kind (the receiver: tb_uart.v).
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_uartcap;
    integer errors = 0, i;
    task fail(input [8*60-1:0] what);
        begin
            errors = errors + 1;
            if (errors < 30) $display("FAIL uartcap: %0s (%0.1f us)", what, $realtime / 1000);
        end
    endtask
    reg clk10 = 0;
    always #50 clk10 = !clk10;
    wire [7:0]  a;
    wire [15:0] d;
    wire        ne, noe, nwe;
    reg  [7:0]  adc = 8'd30, adcb = 8'd40;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_top top (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe), .adc_a(adc),
                .adc_b(adcb), .adc_clk_a(), .adc_clk_b(), .adc_route(), .lcd_clk(), .lcd_rgb(), .dac_d(),
                .dac_clk(), .gen_off(), .gen_range(), .gen_offset(), .probe_comp());
    wire tclk = top.clk;
    integer pos = 0, fired = 0, off_min = 1000, off_max = -1000, off, want_at = 1390, rounds = 1600;
    reg     talk = 0;
    // "FreeHDS " at 20 clocks a bit, 8N1, 1600 clocks a round, without a gap or (rounds 2400) with one: byte k's stop bit
    // has its middle at 200 k + 190. CH2 has it upside down about 70 counts
    reg [63:0] text = "FreeHDS ";
    wire [7:0] now_byte = text[63 - 8 * (pos / 200) -: 8];
    wire [3:0] now_bit = (pos % 200) / 20;
    wire       high = !talk || pos >= 1600 || now_bit == 9 || (now_bit != 0 && now_byte[now_bit - 1]);
    reg        both = 0;                            // CH1's signal at both halves
    always @(posedge tclk) begin
        pos <= pos >= rounds - 1 ? 0 : pos + 1;
        adc  <= high ? 8'd30 : -8'd30;
        adcb <= both ? (high ? 8'd30 : -8'd30) : high ? 8'd40 : 8'd100;
        if (top.core.acq.accept && top.core.acq.fire) begin
            fired = fired + 1;
            off = (pos - want_at + rounds) % rounds;
            if (off < off_min) off_min = off;
            if (off > off_max) off_max = off;
        end
    end
    // A setup on the traffic as it runs: 60 rounds of repeated captures, each trigger where it should be, or none
    task lands(input [15:0] trg, input [15:0] serial, input [15:0] cond, input [15:0] nth, input [15:0] level,
               input integer at, input [8*60-1:0] what);
        begin
            mcu.write(`R_ACQ_CMD, 16'd2);
            mcu.write(`R_TRG_MODE, trg);
            mcu.write(`R_TRG_SERIAL, serial);
            mcu.write(`R_TRG_COND, cond);
            mcu.write(`R_TRG_COUNT, nth);
            mcu.write(`R_TRG_LEVEL, level);
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (40 * 1600) @(posedge tclk);
            {fired, off_min, off_max, want_at} = {32'd0, 32'd1000, -32'sd1000, at};
            repeat (20 * rounds) @(posedge tclk);
            if (at < 0 ? fired != 0 : fired < 19 || fired > 21) fail(what);
            if (at >= 0 && (off_min != 22 || off_max != 22)) fail(what);
            if (errors != 0 && errors < 30) $display("  %0d triggers, %0d to %0d after", fired, off_min, off_max);
        end
    endtask
    reg signed [7:0] was;
    integer rise;
    reg [15:0] r;
    task refused(input want, input [8*60-1:0] why);
        begin
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (30) @(posedge tclk);
            mcu.read(`R_ACQ_STATUS, r);
            if (r[5] !== want) fail(why);
            mcu.write(`R_ACQ_CMD, 16'd2);
        end
    endtask
    task whole;
        begin
            wait (top.rst === 1'b0);
            repeat (20) @(posedge tclk);
            mcu.write(`R_ACQ_PRE, 16'd64);
            mcu.write(`R_ACQ_POST, 16'd64);
            mcu.write(`R_TRG_MODE, 16'h0070);
            mcu.write(`R_TRG_LEVEL, 16'd0);
            mcu.write(`R_TRG_T2_0, 16'd5120);
            mcu.write(`R_TRG_T2_1, 16'd0);
            mcu.write(`R_TRG_T1_0, 16'd1000);
            mcu.write(`R_TRG_COUNT, 16'd0);
            refused(1, "serial without a type was taken");
            mcu.write(`R_TRG_SERIAL, 16'h1E53);
            refused(1, "type 6 was taken");
            mcu.write(`R_TRG_SERIAL, 16'h9B53);
            refused(`FH_I2C == 0, "bit 15, I2C's, in an image with or without it");
            mcu.write(`R_TRG_SERIAL, 16'h1B53);
            mcu.read(`R_TRG_SERIAL, r);
            if (r !== 16'h1B53) fail("TRG_SERIAL doesn't read back");
            mcu.write(`R_TRG_T2_0, 16'd2047);
            refused(1, "a bit below 8 clocks was taken");
            mcu.write(`R_TRG_T2_0, 16'd5120);
            mcu.write(`R_TRG_MODE, 16'h0170);
            refused(1, "AC coupling was taken");
            mcu.write(`R_TRG_MODE, 16'h0078);
            refused(1, "the generator was taken");
            mcu.write(`R_TRG_MODE, 16'h0070);
            refused(0, "a right setup was refused");
            // Singles, each asked for at another moment of the traffic, which never pauses
            repeat (400) @(posedge tclk);
            @(posedge tclk) if (pos != 0) wait (pos == 0);
            talk = 1;
            repeat (40000) @(posedge tclk);             // in step from the silence before
            fired = 0;
            for (i = 0; i < 40; i = i + 1) begin
                mcu.write(`R_ACQ_CMD, 16'd1);
                repeat (2000) @(posedge tclk);
                mcu.read(`R_ACQ_STATUS, r);
                if (r[4:3] !== 2'b11) fail("a single found no byte in a round of the text");
                repeat ($unsigned($random) % 1600) @(posedge tclk);
            end
            if (fired != 40) fail("not one trigger a single");
            // Repeated: every round's S, none missed
            mcu.write(`R_ACQ_MODE, 16'h0080);
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (3200) @(posedge tclk);
            fired = 0;
            repeat (1600 * 50) @(posedge tclk);
            if (fired < 50 || fired > 51) fail("repeated captures missed a round's byte");
            if (off_max - off_min > 1) fail("the trigger's place moves");
            // The record's trigger: PLACE is the hit's own sample, no fraction
            mcu.write(`R_ACQ_CMD, 16'd2);
            mcu.write(`R_ACQ_MODE, 16'h0000);
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (3000) @(posedge tclk);
            mcu.read(`R_ACQ_PLACE, r);
            if (r !== 16'h8000) fail("ACQ_PLACE of a serial trigger isn't a whole sample");
            // And the record says so: S ends with a low bit, so the line rises 10 clocks before the stop bit's middle and
            // the trigger is 7 after it: word 64 less 17
            mcu.write(`R_RD_POS, 16'd0);
            rise = -1;
            was = 0;
            for (i = 0; i < 64; i = i + 1) begin
                mcu.read(`R_RD_DATA, r);
                if (i > 0 && $signed(r[7:0]) > 0 && was < 0) rise = i;
                was = r[7:0];
            end
            if (rise != 47) fail("the record's trigger isn't 7 clocks after the bit's middle");
            if (errors != 0) $display("  the stop bit rises at word %0d", rise);
            // Another value or type leaves the receiver in step; another frame, bit time, channel or polarity doesn't
            mcu.write(`R_TRG_SERIAL, 16'h1A72);
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (30) @(posedge tclk);
            if (top.core.acq.uart_i.synced !== 1'b1) fail("another value restarted the receiver");
            for (i = 0; i < 4; i = i + 1) begin
                case (i)
                    0: mcu.write(`R_TRG_SERIAL, 16'h3B53);
                    1: mcu.write(`R_TRG_T2_0, 16'd5376);
                    2: mcu.write(`R_TRG_MODE, 16'h0074);
                    default: mcu.write(`R_TRG_MODE, 16'h0075);
                endcase
                force top.core.acq.uart_i.synced = 1'b1;
                @(posedge tclk);
                release top.core.acq.uart_i.synced;
                mcu.write(`R_ACQ_CMD, 16'd1);
                repeat (30) @(posedge tclk);
                if (top.core.acq.uart_i.synced !== 1'b0) fail("a new format left the receiver in its old step");
            end
            mcu.write(`R_TRG_T2_0, 16'd5120);
            // What each register is for, on traffic without a gap, then with one
            mcu.write(`R_ACQ_MODE, 16'h0080);
            lands(16'h0070, 16'h1B53, 16'd0, 16'd0, 16'd0, 1390, "CH1's S");
            lands(16'h0075, 16'h1B72, 16'd0, 16'd0, 16'd70, 390, "CH2's r, inverted, about 70");
            lands(16'h0075, 16'h1B72, 16'd0, 16'd0, 16'd0, -1, "CH2 at a level it never passes");
            lands(16'h0070, 16'h1B71, 16'd2, 16'd0, 16'd0, 390, "above q");
            lands(16'h0070, 16'h1B21, 16'd3, 16'd0, 16'd0, 1590, "below !");
            lands(16'h0070, 16'h1953, 16'd0, 16'd3, 16'd0, -1, "a burst without a silence");
            rounds = 2400;
            mcu.write(`R_TRG_T1_0, 16'd400);
            lands(16'h0070, 16'h1953, 16'd0, 16'd3, 16'd0, 410, "the 3rd frame's start");
            mcu.write(`R_TRG_T1_0, 16'd1500);
            lands(16'h0070, 16'h1953, 16'd0, 16'd3, 16'd0, -1, "a silence shorter than T1");
            mcu.write(`R_TRG_T1_0, 16'd400);
            mcu.write(`R_TRG_HYST, 16'd40);
            lands(16'h0070, 16'h1B53, 16'd0, 16'd0, 16'd0, -1, "a signal within the hysteresis");
            mcu.write(`R_TRG_HYST, 16'd12);
            both = 1;
            mcu.write(`R_ACQ_CMD, 16'd2);
            mcu.write(`R_ACQ_MODE, 16'h0082);
            lands(16'h0070, 16'h1B53, 16'd0, 16'd0, 16'd0, 1390, "interleaved");
            // Holdoff of a round and a half: every other S (interleaved samples: 4 ns)
            mcu.write(`R_TRG_HOLD0, 16'd7200);
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (4 * rounds) @(posedge tclk);
            fired = 0;
            repeat (20 * rounds) @(posedge tclk);
            if (fired < 9 || fired > 11) fail("holdoff");
            mcu.write(`R_TRG_HOLD0, 16'd0);
            {both, rounds} = {1'b0, 32'd1600};
            mcu.write(`R_ACQ_CMD, 16'd2);
            mcu.write(`R_ACQ_MODE, 16'h0000);
            // Another kind, then serial again: the receiver begins afresh and falls in again
            mcu.write(`R_TRG_MODE, 16'h0000);
            refused(0, "an edge after serial");
            if (top.core.acq.ser_on !== 1'b0) fail("another kind left the receiver on");
            mcu.write(`R_TRG_MODE, 16'h0070);
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (60000) @(posedge tclk);
            mcu.read(`R_ACQ_STATUS, r);
            if (r[4:3] !== 2'b11) fail("serial after another kind");
            // Our reset puts it all back
            mcu.write(`R_UNLOCK, 16'h5A01);
            mcu.write(`R_RESET_KEY, 16'hFA17);
            repeat (100000) @(posedge tclk);
            mcu.read(`R_TRG_SERIAL, r);
            if (r !== 16'd0 || top.core.acq.ser_on !== 1'b0) fail("serial after a reset");
        end
    endtask
    initial begin
        #900000000 $display("FAIL uartcap: still running");
        $finish;
    end
    initial begin
        whole;
        if (errors == 0) $display("PASS uartcap");
        else $display("FAIL uartcap: %0d errors", errors);
        $finish;
    end
endmodule
