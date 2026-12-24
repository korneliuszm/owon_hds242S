// The ADC clock phase and our sampling edge, through fh_top with models of the PLL and the ADC: each step moves the
// ADC's clock by 125 ps the shorter way, a phase that puts its data change on our rising edge gives bad samples there
// and good ones on the falling edge, and the clocks stop at once without the PLL's lock.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_adc;
    reg clk10;
    initial clk10 = 0;
    always #50 clk10 = !clk10;
    wire [7:0]  a, adc_a, adc_b;
    wire [15:0] d;
    wire        ne, noe, nwe, adc_clk_a, adc_clk_b;
    wire [1:0]  route;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    fh_top dut (.clk_10m(clk10), .bus_a(a), .bus_d(d), .bus_ne(ne), .bus_noe(noe), .bus_nwe(nwe), .adc_a(adc_a),
                .adc_b(adc_b), .adc_clk_a(adc_clk_a), .adc_clk_b(adc_clk_b), .adc_route(route), .fe_att(), .fe_gain(),
                .fe_dc(), .fe_bwl(),
                .fe_pos(), .lcd_clk(), .lcd_hsync(), .lcd_vsync(), .lcd_de(), .lcd_rgb(), .lcd_reset(), .lcd_cs(),
                .lcd_scl(), .lcd_sda(), .backlight(), .buzzer(), .probe_comp());

    // The data change 3 ns after the ADC's edge, and are unsure for 1.5 ns around that
    reg [7:0] ramp;
    initial ramp = 0;
    always #4 ramp = ramp + 8'd1;
    adc_mxt2088 #(.DELAY_NS(3.0), .UNSURE_NS(1.5)) adc (.clk_a(adc_clk_a), .clk_b(adc_clk_b), .in_a(ramp), .in_b(ramp),
                                                         .d_a(adc_a), .d_b(adc_b));

    // Clocks where a half's sample isn't its last plus 2 (a code every 4 ns); interleaved, B must be A's plus 1
    integer  bad, errors, i, edges;
    reg [7:0] last, last_b;
    always @(posedge dut.clk) begin
        if (^dut.core.adc.s_a === 1'bx || dut.core.adc.s_a !== last + 8'd2 || ^dut.core.adc.s_b === 1'bx ||
            dut.core.adc.s_b !== last_b + 8'd2 ||
            (dut.core.adc.clk_late && dut.core.adc.s_b !== dut.core.adc.s_a + 8'd1))
            bad = bad + 1;
        last = dut.core.adc.s_a;
        last_b = dut.core.adc.s_b;
    end
    always @(posedge adc_clk_a) edges = edges + 1;
    realtime ours, lag;
    always @(posedge dut.clk) ours = $realtime;
    always @(posedge adc_clk_a) lag = $realtime - ours;

    reg [15:0] v;
    task phase(input integer n, input integer steps);
        realtime t0;
        begin
            mcu.write(`R_ADC_PHASE, n);
            t0 = $realtime;
            v = 16'h8000;
            while (v[15]) mcu.read(`R_ADC_PHASE, v);
            if (v !== n) begin
                errors = errors + 1;
                $display("phase %0d reads %h", n, v);
            end
            // A step every 17 clocks: the shorter way round takes this long
            if ($realtime - t0 < steps * 136.0 || $realtime - t0 > steps * 136.0 + 500.0) begin
                errors = errors + 1;
                $display("phase %0d: %0.1f ns for %0d steps", n, $realtime - t0, steps);
            end
            repeat (4) @(posedge adc_clk_a);
            if (lag < n * 0.125 + 0.05 || lag > n * 0.125 + 0.15) begin
                errors = errors + 1;
                $display("phase %0d: the ADC's clock %0.3f ns after ours", n, lag);
            end
        end
    endtask
    task run(input integer worst, input integer least, input [8*24-1:0] what);
        begin
            repeat (20) @(posedge dut.clk);
            bad = 0;
            repeat (2000) @(posedge dut.clk);
            if (bad > worst || bad < least) begin
                errors = errors + 1;
                $display("%0s: %0d of 2000 samples bad", what, bad);
            end
        end
    endtask

    // ADC_CLOCK written: its route and later bits as they read back, and the routing balls
    task route_is(input [15:0] w, input [1:0] want);
        begin
            mcu.write(`R_ADC_CLOCK, w);
            mcu.read(`R_ADC_CLOCK, v);
            if (route !== want || v[5:4] !== want || v[6] !== w[6]) begin
                errors = errors + 1;
                $display("ADC_CLOCK %h: balls %b, reads %h", w, route, v);
            end
        end
    endtask
    reg routed;                                   // a routing ball high where none may be
    always @(route) if (route !== 2'b00 && (routed || dut.lock !== 1'b1)) begin
        errors = errors + 1;
        $display("routing balls %b at %0t", route, $realtime);
    end

    initial begin
        routed = 1'b1;
        #1 if (route !== 2'b00) errors = errors + 1;    // from configuration on
    end

    initial begin
        errors = 0;
        bad = 0;
        edges = 0;
        last = 0;
        wait (dut.rst === 1'b0);
        #100 mcu.write(`R_ADC_CLOCK, 16'd1);      // locked: nothing happens
        mcu.write(`R_ADC_PHASE, 16'd9);
        #2000 if (adc_clk_a !== 1'b0 || dut.core.phase.want !== 6'd0) errors = errors + 1;
        mcu.write(`R_UNLOCK, 16'h5A01);
        mcu.write(`R_ADC_CLOCK, 16'h7F);          // the ADC group still shut: nothing taken, late neither
        #200 if (adc_clk_a !== 1'b0) errors = errors + 1;
        mcu.read(`R_ADC_CLOCK, v);
        if (v !== 16'd0) begin
            $display("FAIL adc: ADC_CLOCK %h after a write with the group shut", v);
            errors = errors + 1;
        end
        mcu.write(`R_OPEN, 16'h0002);
        mcu.write(`R_ADC_CLOCK, 16'd1);
        phase(0, 0);
        run(0, 0, "phase 0, rising edge");
        phase(1, 1);
        phase(18, 17);
        phase(63, 19);                            // the shorter way: down through 0
        phase(40, 23);
        run(2000, 1900, "phase 40, rising edge");
        mcu.write(`R_ADC_CLOCK, 16'd13);          // both halves on the falling edge
        mcu.read(`R_ADC_CLOCK, v);
        if (v !== 16'd13) errors = errors + 1;
        run(0, 0, "phase 40, falling edge");
        mcu.write(`R_ADC_CLOCK, 16'd5);
        run(2000, 1900, "phase 40, B on the rising edge");
        mcu.write(`R_ADC_CLOCK, 16'd9);
        run(2000, 1900, "phase 40, A on the rising edge");
        phase(5, 29);
        mcu.write(`R_ADC_CLOCK, 16'd1);
        run(0, 0, "phase 5, rising edge");
        mcu.write(`R_ADC_CLOCK, 16'd3);           // late is taken only while the clocks are off
        mcu.read(`R_ADC_CLOCK, v);
        if (v !== 16'd1) errors = errors + 1;
        mcu.write(`R_ADC_CLOCK, 16'd0);
        mcu.write(`R_ADC_CLOCK, 16'd3);
        mcu.read(`R_ADC_CLOCK, v);
        if (v !== 16'd3) errors = errors + 1;
        run(2000, 1900, "phase 5, interleaved, B rising");    // B's change, 4 ns later, sits on our edge
        mcu.write(`R_ADC_CLOCK, 16'd9);           // B on the falling edge; late stays
        mcu.read(`R_ADC_CLOCK, v);
        if (v !== 16'd11) errors = errors + 1;
        run(0, 0, "phase 5, interleaved");

        // Half A a clock later: b is then 3 codes ahead instead of 1
        mcu.write(`R_ADC_CLOCK, 16'h4B);
        repeat (20) @(posedge dut.clk);
        @(negedge dut.clk) if (dut.core.adc.s_b !== dut.core.adc.s_a + 8'd3) begin
            errors = errors + 1;
            $display("A later: a %h, b %h", dut.core.adc.s_a, dut.core.adc.s_b);
        end

        // The routing balls: one of them or none, never both; low at once with the group shut and without the lock
        routed = 1'b0;
        route_is(16'h2B, 2'b10);                  // CH1 alone: G3
        route_is(16'h1B, 2'b01);                  // CH2 alone: J4
        route_is(16'h3B, 2'b00);
        route_is(16'h4B, 2'b00);
        route_is(16'h2A, 2'b10);                  // the clocks off: the route stays
        route_is(16'h2B, 2'b10);

        // Shutting the lock stops the clocks and a phase change under way
        mcu.write(`R_ADC_PHASE, 16'd40);
        #1000 mcu.write(`R_UNLOCK, 16'h0000);
        #200 if (route !== 2'b00) errors = errors + 1;
        mcu.write(`R_ADC_CLOCK, 16'h2B);
        #200 if (route !== 2'b00) errors = errors + 1;
        edges = 0;
        #5000 mcu.read(`R_ADC_PHASE, v);
        if (edges != 0 || adc_clk_a !== 1'b0 || adc_clk_b !== 1'b0 || v[15] || v[5:0] == 6'd40 || v[5:0] == 6'd5) begin
            errors = errors + 1;
            $display("locked: %0d edges, phase %h", edges, v);
        end
        mcu.read(`R_ADC_CLOCK, v);
        if (v !== 16'd2) errors = errors + 1;     // on and the edges off; late stays, as the clocks are off

        mcu.write(`R_UNLOCK, 16'h5A01);           // running again, then the PLL's lock gone: the clocks low at once
        mcu.write(`R_OPEN, 16'h0002);
        mcu.write(`R_ADC_CLOCK, 16'h23);
        #500 if (route !== 2'b10) errors = errors + 1;
        if (edges == 0) errors = errors + 1;
        force clk10 = 1'b0;
        wait (dut.lock === 1'b0);
        #1 if (route !== 2'b00 || adc_clk_a !== 1'b0 || adc_clk_b !== 1'b0) errors = errors + 1;
        edges = 0;
        #2000 if (edges != 0 || adc_clk_a !== 1'b0 || adc_clk_b !== 1'b0) errors = errors + 1;
        if (errors == 0) $display("PASS adc");
        else $display("FAIL adc: %0d", errors);
        $finish;
    end
endmodule
