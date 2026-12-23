// fh_bus_top, stage 2's image, through its pads with the PLL and multi-boot models: ready, the IDs, SCRATCH under the
// firmware's bench pattern at its timing and at the shortest, the ADC's balls read live and the port's count, nothing
// else answering, the data balls driven only inside a read, and the reload.
`timescale 1ns/1ps
`include "fh_regs.vh"
`include "build_id.vh"
module tb_bustop;
    reg clk10;
    initial clk10 = 0;
    always #50 clk10 = !clk10;
    wire [7:0]  a;
    wire [15:0] d;
    wire        ne, noe, nwe;
    reg  [7:0]  adc_a, adc_b;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    // Stock's output balls: only their pulls (the pin file) hold them, here at 0
    fh_bus_top dut (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe), .adc_a(adc_a),
                    .adc_b(adc_b), .adc_clk_a(1'b0), .adc_clk_b(1'b0), .adc_route(2'b0), .fe_att(2'b0), .fe_gain(6'b0),
                    .fe_dc(2'b0), .fe_bwl(2'b0), .fe_pos(2'b0), .dac_d(14'b0), .dac_clk(1'b0), .gen_off(1'b0),
                    .gen_range(1'b0), .gen_offset(1'b0), .lcd_clk(1'b0), .lcd_hsync(1'b0), .lcd_vsync(1'b0),
                    .lcd_de(1'b0), .lcd_rgb(16'b0), .lcd_reset(1'b0), .lcd_cs(1'b0), .lcd_scl(1'b0), .lcd_sda(1'b0),
                    .backlight(1'b0), .buzzer(1'b0), .probe_comp(1'b0), .meter(2'b0));

    integer    errors, i, wrong, first;
    reg [15:0] v, w, p;
    reg [31:0] x;
    task expect_reg(input [7:0] idx, input [15:0] want);
        begin
            mcu.read(idx, v);
            if (v !== want) begin
                errors = errors + 1;
                $display("register %h: %h, expected %h", idx, v, want);
            end
        end
    endtask

    // The firmware's bench (src/fpga_bench.c): ~p then p to SCRATCH, an ID, SCRATCH back; walking bits, then random
    task bench(input integer n);
        begin
            wrong = 0;
            first = -1;
            x = 32'h2545F491;
            for (i = 0; i < n; i = i + 1) begin
                if (i < 16) p = 16'd1 << i;
                else if (i < 32) p = ~(16'd1 << (i - 16));
                else begin
                    x = x ^ (x << 13);
                    x = x ^ (x >> 17);
                    x = x ^ (x << 5);
                    p = x[15:0];
                    if (p == 16'hB007 || p == 16'h4FF8 || p == 16'hFA17 || p == 16'h05E8)
                        p = p ^ 16'h0100;                   // never reload's or the reset's key (fpga_bench.c)
                end
                mcu.write(`R_SCRATCH, ~p);
                mcu.write(`R_SCRATCH, p);
                mcu.read(i % 2 ? `R_ID1 : `R_ID0, v);
                mcu.read(`R_SCRATCH, w);
                if (v !== (i % 2 ? 16'h4453 : 16'h4648) || w !== p) begin
                    if (first < 0) first = i;
                    wrong = wrong + 1;
                end
            end
            if (wrong != 0) $display("bench: %0d of %0d rounds wrong, the first %0d", wrong, n, first);
            errors = errors + wrong;
        end
    endtask

    // The data balls are driven only while NE and NOE are both low, never by both sides
    integer clash;
    always @(posedge dut.oe) if (ne !== 1'b0 || noe !== 1'b0 || mcu.drive) clash = clash + 1;
    always @(posedge mcu.drive) if (dut.oe !== 1'b0) clash = clash + 1;
    always @(posedge ne or posedge noe) #1 if (dut.oe !== 1'b0) clash = clash + 1;

    initial begin
        errors = 0;
        clash = 0;
        adc_a = 8'h5A;
        adc_b = 8'hC3;
        #500 if (dut.oe !== 1'b0) errors = errors + 1;
        wait (dut.lock === 1'b1);
        #1000 expect_reg(`R_READY, 16'h0000);
        wait (dut.rst === 1'b0);
        repeat (10) @(posedge dut.clk);
        expect_reg(`R_ID0, 16'h4648);
        expect_reg(`R_ID1, 16'h4453);
        expect_reg(`R_READY, 16'h0001);
        expect_reg(`R_VERSION, 16'h8001);
        expect_reg(`R_BUILD0, `FH_BUILD_ID & 32'hFFFF);
        expect_reg(`R_BUILD1, `FH_BUILD_ID >> 16);
        expect_reg(`R_STATUS, 16'h0001);
        expect_reg(`R_SCRATCH, 16'h0000);
        bench(600);

        // The shortest timing that passed for fh_core (gateware-registers.md): a read 112 ns, 11 ns between accesses
        mcu.read_ns = 112.0;
        mcu.gap_ns = 11.0;
        bench(300);
        mcu.read_ns = 141.7;
        mcu.gap_ns = 16.7;

        // The ADC's balls as they stand: two's complement as wired, offset binary, then the port's own count
        repeat (4) @(posedge dut.clk);
        expect_reg(`R_ADC_LIVE, 16'hC35A);
        adc_a = 8'h81;
        adc_b = 8'h7E;
        repeat (4) @(posedge dut.clk);
        expect_reg(`R_ADC_LIVE, 16'h7E81);
        mcu.write(`R_ADC_DATA, 16'h0001);
        expect_reg(`R_ADC_DATA, 16'h0001);
        expect_reg(`R_ADC_LIVE, 16'hFE01);
        mcu.write(`R_ADC_DATA, 16'h0002);
        mcu.read(`R_ADC_LIVE, w);
        mcu.read(`R_ADC_LIVE, v);
        if (v - w < 16'd15 || v - w > 16'd25) begin     // a read and its gap: about 20 clocks of 8 ns
            errors = errors + 1;
            $display("the port's count: %h then %h", w, v);
        end
        mcu.write(`R_ADC_DATA, 16'h0000);

        // Nothing else answers or takes a write, the lock opening nothing
        mcu.write(`R_UNLOCK, 16'h5A01);
        expect_reg(`R_UNLOCK, 16'h0001);
        for (i = 8'h10; i < 9'h100; i = i + 1) begin
            if (i != `R_READY && i != `R_ADC_DATA && i != `R_ADC_LIVE) begin
                mcu.write(i[7:0], 16'hFFFF);
                mcu.read(i[7:0], v);
                if (v !== 16'h0000) begin
                    errors = errors + 1;
                    $display("register %h answers %h", i[7:0], v);
                end
            end
        end
        expect_reg(`R_ADC_CLOCK, 16'h0000);

        // Reload: nothing with a wrong key, once with the right one
        if (dut.reload.mboot.reloads != 0 || dut.reload.mboot.glitches != 0) errors = errors + 1;
        mcu.write(`R_REBOOT_KEY, 16'h0001);
        #20000 if (dut.reload.mboot.reloads != 0) errors = errors + 1;
        mcu.write(`R_REBOOT_KEY, `FH_REBOOT_KEY);
        #20000 if (dut.reload.mboot.reloads != 1 || dut.reload.mboot.addr !== 8'h0D) begin
            errors = errors + 1;
            $display("reload: %0d times, address %h", dut.reload.mboot.reloads, dut.reload.mboot.addr);
        end

        if (clash != 0) $display("data balls driven outside a read: %0d times", clash);
        errors = errors + clash;
        if (errors == 0) $display("PASS bustop");
        else $display("FAIL bustop: %0d", errors);
        $finish;
    end
endmodule
