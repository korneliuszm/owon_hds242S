// bus_slave against the MCU's bus: random accesses at random phases, the data lines' direction, and the shortest
// timings that still work (printed for docs/gateware-registers.md).
`timescale 1ns/1ps
module tb_bus;
    reg clk, rst;
    initial begin
        clk = 0;
        rst = 1;
    end
    always #4.0063 clk = !clk;                    // not a multiple of any bus phase: every alignment comes by

    wire [7:0]  a;
    wire [15:0] d, q;
    wire        ne, noe, nwe, oe, wr, rd_end;
    wire [7:0]  wa, ra;
    wire [15:0] wd;
    mcu_bus mcu (.a(a), .d(d), .ne(ne), .noe(noe), .nwe(nwe));
    reg [15:0]  q_pad = 16'hzzzz;                 // the pad delay timing.sdc allows, as a delay: every change gets out
    always @(q or oe) q_pad <= #15 (oe ? q : 16'hzzzz);
    assign d = q_pad;
    // The lines' skew at our pins: values and strobes each late by their own time, and every edge of every line by up
    // to spread more, but never before that line's edge before it
    real        late_v, late_s, spread;
    integer     sseed;
    realtime    last [0:26];
    function real wait_ns(input integer line, input real late);
        real t;
        begin
            t = $realtime + late + spread * ($unsigned($random(sseed)) % 1000) / 1000.0;
            if (t < last[line] + 0.001) t = last[line] + 0.001;
            last[line] = t;
            wait_ns = t - $realtime;
        end
    endfunction
    reg [7:0]   a_p;
    reg [15:0]  d_p;
    reg         ne_p, noe_p, nwe_p;
    genvar g;
    generate
        for (g = 0; g < 8; g = g + 1) always @(a[g]) a_p[g] <= #(wait_ns(g, late_v)) a[g];
        for (g = 0; g < 16; g = g + 1) always @(d[g]) d_p[g] <= #(wait_ns(8 + g, late_v)) d[g];
    endgenerate
    always @(ne) ne_p <= #(wait_ns(24, late_s)) ne;
    always @(noe) noe_p <= #(wait_ns(25, late_s)) noe;
    always @(nwe) nwe_p <= #(wait_ns(26, late_s)) nwe;
    initial begin
        late_v = 0;
        late_s = 0;
        spread = 0;
        sseed = 7;
        for (sseed = 0; sseed < 27; sseed = sseed + 1) last[sseed] = 0;
        {ne_p, noe_p, nwe_p} = 3'b111;
        a_p = 0;
        d_p = 0;
    end

    // A register file as fh_core builds it: the answer three clocks after the address
    reg [15:0] mem [0:255];
    reg [15:0] rd, rd1, rd2;
    reg [15:0] port_n;                            // index FF is a data port: every read moves it on by one
    reg [15:0] tick = 0;                          // index FE moves every clock, as ADC_LIVE or a status does
    integer    writes, ends, moved = 0;
    realtime   changed = 0;
    always @(d) if (!mcu.noe) changed = $realtime;
    // Checked with NOE falling with NE (the firmware's mode); falling after the setup it is low too briefly for them
    reg        fe_read = 0;                       // noted as NOE falls: the address changes in the step NOE rises
    always @(negedge mcu.noe) fe_read = mcu.a == 8'hFE;
    always @(posedge mcu.noe) if (fe_read && mcu.noe_with_ne && $realtime - changed < mcu.sample_ns) moved = moved + 1;
    always @(posedge clk) begin
        tick <= tick + 16'd1;
        rd1 <= ra == 8'hFF ? port_n : ra == 8'hFE ? tick : mem[ra];
        rd2 <= rd1;
        rd <= rd2;
        if (wr) begin
            mem[wa] <= wd;
            writes = writes + 1;
        end
        if (rd_end) begin
            ends = ends + 1;
            if (ra == 8'hFF) port_n <= port_n + 16'd1;
        end
    end
    bus_slave #(.RD_LATENCY(3)) dut (.clk(clk), .rst(rst), .pin_a(a_p), .pin_d(d_p), .pin_ne(ne_p), .pin_noe(noe_p),
                .pin_nwe(nwe_p), .pin_q(q),
                   .pin_oe(oe), .wr(wr), .wr_addr(wa), .wr_data(wd), .rd_addr(ra), .rd_data(rd), .rd_end(rd_end));

    integer errors, dir_errors, checks;
    always @(oe or ne_p or noe_p) #0.1 begin          // after the gates settle
        checks = checks + 1;
        if (oe !== (!ne_p && !noe_p)) dir_errors = dir_errors + 1;
        if (oe && mcu.drive && late_s == 0 && spread == 0) dir_errors = dir_errors + 1;
    end

    reg [15:0] shadow [0:255];
    reg [15:0] got, want_port;
    integer    seed, i, n, w0, e0;
    reg [7:0]  addr;
    reg [15:0] data;
    task burst(input integer count, output integer bad);  // random back-to-back accesses, then every register read
        integer reads, m0;
        begin
            bad = 0;
            m0 = moved;
            repeat (4) @(posedge clk);
            #($unsigned($random(seed)) % 8000 / 1000.0);
            w0 = writes;
            e0 = ends;
            n = 0;
            reads = 0;
            for (i = 0; i < count; i = i + 1) begin
                addr = $unsigned($random(seed));
                data = $unsigned($random(seed));
                case ($unsigned($random(seed)) % 4)
                    0, 1: if (addr != 8'hFF) begin
                        mcu.write(addr, data);
                        shadow[addr] = data;
                        n = n + 1;
                    end
                    2: if (addr != 8'hFF) begin
                        if ($unsigned($random(seed)) % 8 == 0) addr = 8'hFE;
                        mcu.read(addr, got);
                        reads = reads + 1;
                        if (got !== shadow[addr] && addr != 8'hFE) bad = bad + 1;    // FE: settled in time, below
                    end
                    3: begin
                        mcu.read(8'hFF, got);
                        reads = reads + 1;
                        if (got !== want_port) bad = bad + 1;
                        want_port = want_port + 16'd1;
                    end
                endcase
            end
            #100;
            bad = bad + moved - m0;                 // FE's value still moving when the MCU takes it
            if (writes - w0 != n) bad = bad + 1;    // none lost, none doubled
            if (ends - e0 != reads) bad = bad + 1;
            want_port = port_n;
            for (i = 0; i < 255; i = i + 1) if (mem[i] !== shadow[i]) begin
                bad = bad + 1;
                shadow[i] = mem[i];
            end
        end
    endtask
    task stock_timing;
        begin
            mcu.setup_ns = 41.7;
            mcu.strobe_ns = 75.0;
            mcu.hold_ns = 7.3;
            mcu.read_ns = 141.7;
            mcu.gap_ns = 16.7;
            mcu.noe_with_ne = 1;
        end
    endtask

    integer bad, kind;
    real    t, best;
    initial begin
        errors = 0;
        dir_errors = 0;
        checks = 0;
        writes = 0;
        ends = 0;
        port_n = 0;
        want_port = 0;
        seed = 1;
        for (i = 0; i < 256; i = i + 1) begin
            mem[i] = i * 257;
            shadow[i] = i * 257;
        end
        #100 rst = 0;
        #100;

        burst(20000, bad);
        $display("firmware's timing: %0d errors in 20000 accesses", bad);
        errors = errors + bad;
        mcu.noe_with_ne = 0;
        burst(5000, bad);
        $display("NOE falling after the address setup, values that stand still: %0d errors in 5000", bad);
        errors = errors + bad;
        stock_timing;
        late_v = 3.0;
        burst(5000, bad);
        $display("address and data 3 ns late: %0d errors in 5000", bad);
        errors = errors + bad;
        late_v = 0;
        late_s = 3.0;
        burst(5000, bad);
        $display("strobes 3 ns late: %0d errors in 5000", bad);
        errors = errors + bad;
        late_s = 0;
        spread = 4.0;
        burst(20000, bad);
        $display("every edge up to 4 ns late on its own: %0d errors in 20000", bad);
        errors = errors + bad;
        spread = 0;

        // A second write to the same place, and reads of one port with nothing between
        mcu.write(8'h10, 16'h1111);
        mcu.write(8'h10, 16'h2222);
        mcu.read(8'h10, got);
        shadow[8'h10] = 16'h2222;
        if (got !== 16'h2222) errors = errors + 1;

        // NE without a strobe, and strobes meant for another chip
        w0 = writes;
        mcu.ne = 0;
        #100 mcu.ne = 1;
        #50 mcu.nwe = 0;
        #100 mcu.nwe = 1;
        #50 mcu.noe = 0;
        #50 if (oe !== 1'b0) errors = errors + 1;
        #50 mcu.noe = 1;
        #100 if (writes != w0) errors = errors + 1;

        // Each phase shortened alone until it breaks
        for (kind = 0; kind < 8; kind = kind + 1) begin
            stock_timing;
            mcu.noe_with_ne = kind != 4 && kind != 6;
            spread = kind == 7 ? 4.0 : 0.0;
            best = -1;
            bad = 0;
            for (t = (kind == 2 || kind == 6) ? 141.0 : kind == 1 ? 75.0 : 16.0; t >= 0 && bad == 0; t = t - 1.0) begin
                case (kind)
                    0: mcu.setup_ns = t;
                    1: mcu.strobe_ns = t;
                    2: begin
                        mcu.read_ns = t;
                        mcu.setup_ns = 0;     // means nothing to a mode 1 read
                    end
                    6: mcu.read_ns = t;
                    3: mcu.hold_ns = t;
                    4, 5, 7: mcu.gap_ns = t;
                endcase
                if (kind == 1) only_writes(400, bad);
                else burst(kind == 7 ? 6000 : 1500, bad);
                if (bad == 0) best = t;
            end
            case (kind)
                0: $display("shortest address setup: %0.0f ns", best);
                1: $display("shortest NWE low: %0.0f ns", best);
                2: $display("shortest read (data needed %0.1f ns before its end): %0.0f ns", mcu.sample_ns, best);
                3: $display("shortest NWE high to NE high: %0.0f ns", best);
                4: $display("shortest NE high, strobes falling after the address setup: %0.0f ns", best);
                5: $display("shortest NE high when NOE falls with NE: %0.0f ns", best);
                6: $display("shortest read with NOE falling after the address setup, values that stand still: %0.0f ns",
                            best);
                7: $display("shortest NE high, NOE with NE, every edge up to 4 ns late: %0.0f ns", best);
            endcase
            if (best < 0 || (kind == 0 && best > 30) || (kind == 2 && best > 115) ||
                ((kind == 4 || kind == 5 || kind == 7) && best > 15))
                errors = errors + 1;
            #200;
            want_port = port_n;
        end

        if (dir_errors != 0) $display("data lines driven at the wrong time: %0d of %0d", dir_errors, checks);
        errors = errors + dir_errors;
        if (errors == 0) $display("PASS bus (%0d direction checks)", checks);
        else $display("FAIL bus: %0d", errors);
        $finish;
    end
    task only_writes(input integer count, output integer bad);
        integer k;
        begin
            bad = 0;
            repeat (4) @(posedge clk);
            w0 = writes;
            for (k = 0; k < count; k = k + 1) begin
                addr = k % 255;
                data = $unsigned($random(seed));
                mcu.write(addr, data);
                shadow[addr] = data;
            end
            #100 if (writes - w0 != count) bad = bad + 1;
            for (i = 0; i < 255; i = i + 1) if (mem[i] !== shadow[i]) begin
                bad = bad + 1;
                shadow[i] = mem[i];
            end
        end
    endtask
endmodule
