// Serial triggers with I2C in the whole design, through the MCU's bus (docs/gateware-i2c.md): refused setups, both ways round, SCL's own
// level, the trigger's place in the record, repeated captures, and UART before and after (the receiver alone: tb_i2c.v).
// An image without I2C refuses it all.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_i2ccap;
    integer errors = 0, i;
    task fail(input [8*60-1:0] what);
        begin
            errors = errors + 1;
            if (errors < 30) $display("FAIL i2ccap: %0s (%0.1f us)", what, $realtime / 1000);
        end
    endtask
    reg clk10 = 0;
    always #50 clk10 = !clk10;
    wire [7:0]  a;
    wire [15:0] d;
    wire        ne, noe, nwe;
    reg  [7:0]  adc = 8'd30, adcb = 8'd90;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_top top (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe), .adc_a(adc),
                .adc_b(adcb), .adc_clk_a(), .adc_clk_b(), .adc_route(), .lcd_clk(), .lcd_rgb(), .dac_d(),
                .dac_clk(), .gen_off(), .gen_range(), .gen_offset(), .probe_comp());
    wire tclk = top.clk;

    // A round of 4000 clocks at 100 a bit: START, A1 (50 read), acknowledged, C3, not acknowledged, repeated START, A0
    // (50 write), acknowledged, 37, acknowledged, STOP. A bit: SCL low for 50, high for 50, SDA moving 10 into the low
    localparam ROUND = 5000, START = 100;
    reg [35:0] first_ = {8'hA1, 1'b0, 8'hC3, 1'b1, 18'd0};
    reg [17:0] second = {8'hA0, 1'b0, 8'h37, 1'b0};
    integer pos = 0, p, bitn;
    reg     sda = 1, scl = 1, swap = 0;
    task lines;                                     // from pos
        begin
            {sda, scl} = 2'b11;
            p = pos - START;
            if (p >= 0 && p < 50) sda = 0;
            else if (p >= 50 && p < 1850) begin     // 18 bits
                bitn = (p - 50) / 100;
                scl = (p - 50) % 100 >= 50;
                sda = (p - 50) % 100 < 10 ? (bitn == 0 ? 1'b0 : first_[36 - bitn]) : first_[35 - bitn];
            end else if (p >= 1850 && p < 2000) begin       // the repeated START at 1950
                scl = p >= 1900;
                sda = p < 1950;
            end else if (p >= 2000 && p < 3800) begin
                bitn = (p - 2000) / 100;
                scl = (p - 2000) % 100 >= 50;
                sda = (p - 2000) % 100 < 10 ? (bitn == 0 ? 1'b0 : second[18 - bitn]) : second[17 - bitn];
            end else if (p >= 3800 && p < 3900) begin       // the STOP at 3900
                scl = p >= 3850;
                sda = 0;
            end
        end
    endtask
    // A bit k of the first half rises at START + 50 + 100 k + 50; of the second at START + 2000 + 100 k + 50
    localparam AT_START = START, AT_READ = START + 900, AT_NACK = START + 1800, AT_AGAIN = START + 1950,
               AT_WRITE = START + 2850, AT_DATA = START + 3750, AT_STOP = START + 3900;
    integer fired = 0, off_min = 1000, off_max = -1000, off, want_at = 0, gap = 0;
    always @(posedge tclk) begin
        pos = pos >= ROUND - 1 ? 0 : pos + 1;
        lines;
        // SDA about 0 and SCL about 60, or the other way round
        adc  <= swap ? (scl ? 8'd90 : 8'd30) : sda ? 8'd30 : -8'd30;
        adcb <= swap ? (sda ? 8'd30 : -8'd30) : scl ? 8'd90 : 8'd30;
        if (top.core.acq.accept && top.core.acq.fire) begin
            fired = fired + 1;
            off = (pos - want_at + ROUND) % ROUND;
            if (off < off_min) off_min = off;
            if (off > off_max) off_max = off;
        end
    end
    // A setup: 10 rounds of repeated captures, each trigger where it should be, or none
    task lands(input [15:0] trg, input [15:0] serial, input [15:0] addr, input [15:0] mask, input [15:0] cond, input [15:0] nth,
               input integer at, input integer each, input [8*60-1:0] what);
        begin
            mcu.write(`R_ACQ_CMD, 16'd2);
            mcu.write(`R_TRG_MODE, trg);
            mcu.write(`R_TRG_SERIAL, serial);
            mcu.write(`R_TRG_T2_0, addr);
            mcu.write(`R_TRG_T2_1, mask);
            mcu.write(`R_TRG_COND, cond);
            mcu.write(`R_TRG_COUNT, nth);
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (2 * ROUND) @(posedge tclk);
            while (pos != ROUND - 50) @(posedge tclk);
            {fired, off_min, off_max, want_at} = {32'd0, 32'd1000000, -32'sd1000000, at};
            repeat (10 * ROUND) @(posedge tclk);
            if (fired != 10 * each) fail(what);
            if (each == 1 && (off_min != off_max || (gap != 0 && off_min != gap))) fail(what);
            if (each == 1 && gap == 0) gap = off_min;
            if (errors != 0 && errors < 30) $display("  %0d triggers, %0d to %0d after", fired, off_min, off_max);
        end
    endtask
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
    integer edge_at;
    reg     was;
    task record(input integer word, input fall, input scl_, input [8*60-1:0] what);     // the last edge before the trigger, word 64
        begin
            mcu.write(`R_ACQ_CMD, 16'd2);
            mcu.write(`R_ACQ_MODE, 16'h0000);
            mcu.write(`R_ACQ_CMD, 16'd1);
            repeat (3 * ROUND) @(posedge tclk);
            mcu.read(`R_ACQ_PLACE, r);
            if (r !== 16'h8000) fail("ACQ_PLACE of an I2C trigger isn't a whole sample");
            mcu.write(`R_RD_POS, 16'd0);
            edge_at = -1;
            for (i = 0; i < 64; i = i + 1) begin
                mcu.read(`R_RD_DATA, r);
                if (i > 0 && was == fall && (scl_ ? $signed(r[15:8]) > 60 : $signed(r[7:0]) > 0) == !fall) edge_at = i;
                was = scl_ ? $signed(r[15:8]) > 60 : $signed(r[7:0]) > 0;
            end
            if (edge_at != 64 - word) begin
                fail(what);
                $display("  the edge is at word %0d", edge_at);
            end
            mcu.write(`R_ACQ_MODE, 16'h0080);
        end
    endtask
    task whole;
        begin
            wait (top.rst === 1'b0);
            repeat (20) @(posedge tclk);
            mcu.read(`R_FEATURES, r);
            if (r[13:12] !== {`FH_I2C != 0, 1'b0}) fail("FEATURES bits 13, 12");
            mcu.write(`R_ACQ_PRE, 16'd64);
            mcu.write(`R_ACQ_POST, 16'd64);
            mcu.write(`R_TRG_MODE, 16'h0070);
            mcu.write(`R_TRG_LEVEL, 16'd0);
            mcu.write(`R_TRG_LEVEL2, 16'd60);
            mcu.write(`R_TRG_T2_0, 16'd0);
            mcu.write(`R_TRG_T2_1, 16'd0);
            mcu.write(`R_TRG_COUNT, 16'd0);
            mcu.write(`R_TRG_SERIAL, 16'h9900);
            refused(`FH_I2C == 0, "a START's setup");
            if (`FH_I2C != 0) begin
                mcu.write(`R_TRG_SERIAL, 16'h9800);
                refused(1, "I2C without a type was taken");
                mcu.write(`R_TRG_SERIAL, 16'h9F00);
                refused(1, "I2C's type 7 was taken");
                mcu.write(`R_TRG_SERIAL, 16'h9100);
                refused(1, "I2C's bytes of 7 bits were taken");
                mcu.write(`R_TRG_SERIAL, 16'h9E00);
                refused(0, "I2C's type 6 was refused");
                mcu.write(`R_ACQ_MODE, 16'h0002);
                refused(1, "I2C on interleaved samples was taken");
                mcu.write(`R_ACQ_MODE, 16'h0000);
                mcu.write(`R_TRG_MODE, 16'h0170);
                refused(1, "AC coupling was taken");
                mcu.write(`R_TRG_MODE, 16'h0078);
                refused(1, "the generator was taken");
                mcu.write(`R_TRG_SERIAL, 16'h1B53);
                mcu.write(`R_TRG_MODE, 16'h0070);
                refused(1, "UART without a bit time was taken");
                mcu.write(`R_ACQ_MODE, 16'h0080);
                for (i = 0; i < 2; i = i + 1) begin             // SDA on CH1, then on CH2
                    swap = i;
                    lands(i ? 16'h0074 : 16'h0070, 16'h9A00, 16'h0000, 16'h0000, 0, 0, AT_STOP, 1, "a STOP");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9B00, 16'h0000, 16'h0000, 0, 0, AT_AGAIN, 1, "a repeated START");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9900, 16'h0000, 16'h0000, 0, 0, AT_START, 2, "both STARTs");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9C00, 16'hFFA1, 16'h0000, 0, 0, AT_READ, 1, "address 50, read");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9C00, 16'hFFA0, 16'h0000, 0, 0, AT_WRITE, 1, "address 50, write");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9C00, 16'hFEA0, 16'h0000, 0, 0, AT_READ, 2, "address 50, either");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9C00, 16'hFEA2, 16'h0000, 0, 0, AT_READ, 0, "address 51");
                    lands(i ? 16'h0074 : 16'h0070, 16'hDE00, 16'h0000, 16'h0000, 0, 0, AT_NACK, 1, "a missing acknowledge");
                    lands(i ? 16'h0074 : 16'h0070, 16'hDC00, 16'h0000, 16'h0000, 0, 0, AT_NACK, 0, "an address's");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9D37, 16'h0000, 16'h00FF, 0, 0, AT_DATA, 1, "37 anywhere");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9D37, 16'hFFA1, 16'h00FF, 0, 0, AT_DATA, 0, "37 read from 50");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9DC0, 16'hFFA1, 16'h00F0, 0, 1, AT_NACK, 1, "Cx, the first byte read from 50");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9D37, 16'h0000, 16'h00FF, 2, 0, AT_NACK, 1, "above 37");
                    lands(i ? 16'h0074 : 16'h0070, 16'h9D37, 16'h0000, 16'h00FF, 0, 2, AT_DATA, 0, "37 as the second byte");
                end
                mcu.write(`R_TRG_LEVEL2, 16'd110);
                lands(16'h0074, 16'h9A00, 16'h0000, 16'h0000, 0, 0, AT_STOP, 0, "SCL at a level it never passes");
                mcu.write(`R_TRG_LEVEL2, 16'd60);
                swap = 0;
                lands(16'h0070, 16'h9A00, 16'h0000, 16'h0000, 0, 0, AT_STOP, 1, "a STOP again");
                record(18, 0, 0, "the record's STOP isn't 18 samples before the trigger");
                lands(16'h0070, 16'h9D37, 16'h0000, 16'h00FF, 0, 0, AT_DATA, 1, "37 again");
                record(18, 0, 1, "the record's ninth clock isn't 18 samples before the trigger");
                // UART after it: a bit time again, or refused
                mcu.write(`R_TRG_SERIAL, 16'h1B53);
                mcu.write(`R_TRG_T2_0, 16'd100);
                mcu.write(`R_TRG_T2_1, 16'd0);
                refused(1, "UART with I2C's address as its bit time was taken");
                mcu.write(`R_TRG_T2_0, 16'd5120);
                refused(0, "UART after I2C was refused");
            end
        end
    endtask
    initial begin
        #900000000 $display("FAIL i2ccap: still running");
        $finish;
    end
    initial begin
        whole;
        if (`FH_I2C != 0) $display("i2ccap: a trigger %0d clocks after the edge at the pins", gap);
        if (errors == 0) $display("PASS i2ccap");
        else $display("FAIL i2ccap: %0d errors", errors);
        $finish;
    end
endmodule
