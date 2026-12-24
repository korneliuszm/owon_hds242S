// The generator at its balls through the MCU's bus: gen_model.py's script and the DAC's codes at its clock's rises,
// the clock stopped before and in mid-run, and watches on the off code and on the data's timing.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_gen;
    reg clk10, stop;
    initial {clk10, stop} = 2'b00;
    always #50 if (!stop) clk10 = !clk10;
    wire [7:0]  a;
    wire [15:0] d;
    wire        ne, noe, nwe;
    wire [13:0] dac;
    wire        dac_clk, off, range, offset;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_top dut (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe), .adc_a(8'd0),
                .adc_b(8'd0), .adc_clk_a(), .adc_clk_b(), .adc_route(), .lcd_clk(), .lcd_rgb(), .dac_d(dac),
                .dac_clk(dac_clk), .gen_off(off), .gen_range(range), .gen_offset(offset));
    localparam [13:0] MID = 14'h2000;

    integer errors, fd, fo, r, line, n, i, h1, h2, wait_ns, played;
    reg     quiet;
    realtime quiet_from, t_data, t_edge;
    reg [8*4-1:0] cmd;
    reg [1023:0]  name;
    reg [7:0]  idx, idx2;
    reg [15:0] val, val2, v;
    initial begin
        errors = 0;
        quiet = 1'b1;
        quiet_from = 0;
        t_data = 0;
        t_edge = 0;
        played = 0;
    end
    task fail(input [8*48-1:0] what);
        begin
            errors = errors + 1;
            if (errors < 20)
                $display("FAIL gen: %0s at line %0d, %0.3f us: dac %h off %b range %b offset %b", what, line,
                         $realtime / 1000, dac, off, range, offset);
        end
    endtask
    wire safe = dac === MID && off === 1'b1;    // in every state but playing; the PWMs: duty
    localparam [15:0] NOMINAL = `FH_GEN_ZERO, UNIT_ZERO = 16'h17B7;     // gen_model.py's ZERO_UNIT

    // Off means 2000; and the DAC's data never moves within 3.5 ns of its clock's rise (4 ns each way here)
    always @(posedge dut.clk) if (quiet && $realtime > quiet_from && dac !== MID) fail("played while off");
    always @(dac) begin
        if ($realtime > 0 && $realtime - t_edge < 3.5) fail("data moved just after the clock");
        t_data = $realtime;
    end
    always @(posedge dac_clk) begin
        if ($realtime - t_data < 3.5) fail("data moved just before the clock");
        t_edge = $realtime;
        if (dac !== MID) played = played + 1;
    end

    task capture(input integer count);
        begin
            fork
                begin
                    mcu.write(idx, val);
                    if (idx2 != 8'hFF) begin
                        #(wait_ns);
                        mcu.write(idx2, val2);
                    end
                end
                begin
                    $fwrite(fo, "c");
                    repeat (count) @(posedge dac_clk) $fwrite(fo, " %h", dac);
                    $fwrite(fo, "\n");
                end
            join
        end
    endtask
    task duty;                                      // one whole period of the PWMs, after the old one's
        begin
            repeat (12500) @(posedge dut.clk);
            h1 = 0;
            h2 = 0;
            repeat (12500) @(negedge dut.clk) begin
                h1 = h1 + range;
                h2 = h2 + offset;
            end
        end
    endtask

    initial begin
        #1 if (!safe || dac_clk !== 1'b0) fail("from configuration on");
        stop = 1;                                   // a board without its clock
        #20000 if (!safe || dac_clk !== 1'b0 || range !== 1'b0 || offset !== 1'b0) fail("no clock");
        stop = 0;
        wait (dut.lock === 1'b1);                   // in our reset already: the nominal 0 V code
        duty;
        if (h2 != NOMINAL || dut.rst !== 1'b1) fail("0 V while in reset");
        wait (dut.rst === 1'b0);
        #100 if (!safe) fail("after reset");
        duty;
        if (h1 != `FH_GEN_RANGE || h2 != NOMINAL) fail("0 V after reset");
        if (!$value$plusargs("cases=%s", name)) $finish;
        fd = $fopen(name, "r");
        if (!$value$plusargs("out=%s", name)) $finish;
        fo = $fopen(name, "w");
        line = 0;
        while ($fscanf(fd, "%s", cmd) == 1) begin
            line = line + 1;
            case (cmd[7:0])
                "w": begin
                    r = $fscanf(fd, "%h %h", idx, val);
                    mcu.write(idx, val);
                end
                "r": begin
                    r = $fscanf(fd, "%h %h", idx, val);
                    mcu.read(idx, v);
                    if (v !== val) begin
                        fail("a read");
                        if (errors < 20) $display("  %h read %h, not %h", idx, v, val);
                    end
                end
                "e": begin
                    r = $fscanf(fd, "%h", val);
                    #100 if (off !== val[0]) fail("gen_off");
                end
                "d": begin
                    r = $fscanf(fd, "%h %h", val, val2);
                    duty;
                    if (h1 != val || h2 != val2) begin
                        fail("PWM duty");
                        if (errors < 20) $display("  high %0d and %0d clocks, not %0d and %0d", h1, h2, val, val2);
                    end
                end
                "q": begin
                    r = $fscanf(fd, "%h", val);
                    quiet = val[0];
                    quiet_from = $realtime + 200;
                end
                "c": begin
                    r = $fscanf(fd, "%d %h %h %d %h %h", n, idx, val, wait_ns, idx2, val2);
                    #200 capture(n);                // the last write's codes are out of the pipeline
                end
                default: fail("an unknown command");
            endcase
        end
        $fclose(fo);

        // The script leaves the output playing: the clock goes away, then comes back into reset
        i = played;
        #2000 if (played == i) fail("not playing at the end");
        stop = 1;
        #5000 if (!safe || dac_clk !== 1'b0) fail("clock lost in mid-run");
        stop = 0;
        wait (dut.lock === 1'b1);
        wait (dut.rst === 1'b0);
        #2000 if (!safe) fail("after the clock came back");
        duty;                                       // locked, the registers reset: the unit's code all the same
        if (h2 != UNIT_ZERO) fail("the unit's 0 V code after a lost clock");
        mcu.read(`R_GEN_ZERO, v);
        if (v !== UNIT_ZERO) fail("GEN_ZERO after a lost clock");
        mcu.write(`R_UNLOCK, 16'h5A01);
        mcu.write(`R_OPEN, 16'h0010);
        mcu.read(`R_GEN_ON, v);
        #2000 if (v !== 16'd0 || dac !== MID || off !== 1'b1) fail("open after the reset");
        if (played < 1000) fail("too little played to tell");
        if (errors == 0) $display("PASS gen (%0d codes away from mid-scale)", played);
        else $display("FAIL gen: %0d", errors);
        $finish;
    end
endmodule
