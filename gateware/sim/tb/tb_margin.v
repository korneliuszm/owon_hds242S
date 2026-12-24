// The first RD_DATA read after an RD_POS write, NOE falling soon after NWE rises, its edges on time or up to 4 ns late.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_margin;
    reg clk = 0, rst = 1;
    always #4 clk = !clk;
    wire [7:0]  a;
    wire [15:0] d, q;
    wire        ne, noe, nwe, oe;
    assign d = oe ? q : 16'hzzzz;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_core cn (.clk(clk), .rst(rst), .pll_lock(1'b1), .alive(1'b1), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe),
                .bus_nwe(nwe), .adc_a_rise(8'd0), .adc_a_fall(8'd0), .adc_b_rise(8'd0), .adc_b_fall(8'd0),
                .adc_step_done(1'b1), .bus_q(q), .bus_oe(oe), .px_start(1'b0), .px_ready(1'b1),
                .px_x(9'd0), .px_y(8'd0));
    integer    k, tries, wrong, n, late, errors;
    reg [15:0] v, w0, p;
    real       total [0:4];
    initial begin
        // the firmware gives 25 ns: at least 20 ns must do with late edges, 16 ns without
        total[0] = 25.0; total[1] = 22.0; total[2] = 20.0; total[3] = 18.0; total[4] = 16.0;
        errors = 0;
        repeat (40) @(posedge clk);
        #1 rst = 0;
        #100;
        mcu.write(`R_ADC_DATA, 16'h0002);
        mcu.write(`R_ACQ_DIV0, 16'd3);
        mcu.write(`R_ACQ_PRE, 16'h4000);
        mcu.write(`R_ACQ_POST, 16'h4000);
        mcu.write(`R_ACQ_CMD, 16'd1);
        v = 0;
        for (tries = 0; !v[3] && tries < 40000; tries = tries + 1) mcu.read(`R_ACQ_STATUS, v);
        mcu.write(`R_RD_POS, 16'd0);
        mcu.read(`R_ACQ_STATUS, v);
        mcu.read(`R_RD_DATA, w0);
        for (late = 0; late < 2; late = late + 1)
            for (n = 0; n < (late ? 3 : 5); n = n + 1) begin
                wrong = 0;
                for (k = 0; k < 1000; k = k + 1) begin
                    p = $urandom & 16'h7FFF;
                    #($urandom % 100 * 0.1);
                    mcu.hold_ns = 7.3;
                    // late: NWE's edge reaches the FPGA up to 4 ns after NOE's would
                    mcu.gap_ns = total[n] - 7.3 - (late ? $urandom % 41 * 0.1 : 0.0);
                    mcu.write(`R_RD_POS, p);
                    mcu.gap_ns = 16.7;
                    mcu.read(`R_RD_DATA, v);
                    if (v !== w0 + 16'd3 * p) wrong = wrong + 1;
                end
                if (wrong != 0) begin
                    $display("FAIL margin: NWE high to NOE low %0.1f ns%0s: %0d of 1000 first reads wrong", total[n],
                             late ? " less up to 4 ns" : "", wrong);
                    errors = errors + 1;
                end
            end
        if (errors == 0) $display("PASS margin");
        $finish;
    end
endmodule
