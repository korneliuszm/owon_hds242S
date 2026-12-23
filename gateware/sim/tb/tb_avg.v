// average.v on a small record through record_port's timing: run.py makes captures (sim/avg_model.py), this plays them
// and writes down every average after every walk. Here: its pace, and no write outside the averages.
`timescale 1ns/1ps
module tb_avg;
    localparam AW = 10, HALF = 1 << (AW - 1);
    reg clk = 0, rst = 1;
    always #4 clk = !clk;
    reg                restart = 0, go = 0, real_trg = 0, two = 0, load = 0, r_req = 0;
    reg          [2:0] log2n = 1;
    reg     [AW-2:0]   first = 0;
    reg signed  [10:0] place = 0;
    reg     [AW-1:0]   total = 1, l_addr = 0, r_addr = 0;
    reg         [15:0] l_data = 0;
    wire               req, gnt, val, we, busy, done, full, r_gnt, r_val;
    wire    [AW-1:0]   addr, waddr, raddr;
    wire        [15:0] wdata, rdata, count;
    reg                deny = 0;            // the port's other readers
    average #(.AW(AW)) dut (.clk(clk), .rst(rst), .restart(restart), .go(go), .real_trg(real_trg), .two(two),
                            .log2n(log2n), .first(first), .place(place[10:7]), .total(total), .req(req), .addr(addr),
                            .gnt(gnt), .val(val), .rdata(rdata), .we(we), .waddr(waddr), .wdata(wdata), .busy(busy),
                            .done(done), .count(count), .full(full));
    record_port #(.AW(AW)) port_r (.clk(clk), .c_req(1'b0), .c_addr({AW{1'b0}}),
                                   .a_req(r_req || deny), .a_addr(r_addr), .a_gnt(r_gnt), .a_val(r_val),
                                   .b_req(req), .b_addr(addr), .b_gnt(gnt), .b_val(val), .a_mask({AW{1'b1}}),
                                   .a_base({AW{1'b0}}), .b_mask({AW{1'b1}}), .b_base({AW{1'b0}}), .raddr(raddr));
    record_mem #(.AW(AW)) mem (.clk(clk), .we(load || we), .waddr(load ? l_addr : waddr),
                               .wdata(load ? l_data : wdata), .raddr(raddr), .rdata(rdata));
    integer fi, fo, got, t, n, caps, words, stalls, cut, i, j, k, errors = 0, at, p, rl, writes = 0, runs = 0;
    reg [15:0] w;
    reg [1023:0] name;
    always @(posedge clk) #1 deny = stalls != 0 && $unsigned($random) % stalls != 0;
    always @(negedge clk) begin
        if (we) writes = writes + 1;
        if (we && waddr >= total) errors = errors + 1;
        if (we && load) errors = errors + 1;
    end
    initial begin
        stalls = 0;
        if (!$value$plusargs("cases=%s", name)) $finish;
        fi = $fopen(name, "r");
        if (!$value$plusargs("out=%s", name)) $finish;
        fo = $fopen(name, "w");
        repeat (4) @(posedge clk);
        #1 rst = 0;
        for (i = 0; i < HALF; i = i + 1) begin                  // a first average takes the old word away again: known ones
            {load, l_addr, l_data} = {1'b1, i[AW-1:0], 16'h5A5A};
            @(posedge clk) #1;
        end
        load = 0;
        while ($fscanf(fi, "%d %d %d %d %d", t, n, i, k, caps) == 5) begin
            {two, total, log2n} = {t[0], n[AW-1:0], i[2:0]};
            runs = runs + 1;
            @(posedge clk) #1 restart = 1;
            @(posedge clk) #1 restart = 0;
            for (j = 0; j < caps; j = j + 1) begin
                got = $fscanf(fi, "%d %d %d %d %d", at, p, rl, cut, words);
                {first, place, real_trg} = {at[AW-2:0], p[10:0], rl[0]};
                for (i = 0; i < words; i = i + 1) begin
                    got = $fscanf(fi, "%h", w);
                    {load, l_addr, l_data} = {1'b1, 1'b1, first + i[AW-2:0], w};
                    @(posedge clk) #1;
                end
                {load, go} = 2'b01;
                stalls = k;
                writes = 0;
                @(posedge clk) #1 go = 0;
                if (busy !== 1'b1) errors = errors + 1;
                for (i = 1; !done && i < 20 * n + 100 && !(cut != 0 && i == cut); i = i + 1) @(posedge clk) #1;
                if (cut != 0 && i == cut && !done) begin        // a start in the middle: nothing is left of it
                    restart = 1;
                    @(posedge clk) #1 restart = 0;
                    writes = 0;
                    repeat (8) @(posedge clk);
                    #1 if (busy || req || writes != 0 || count != 0 || full) errors = errors + 1;
                    $fwrite(fo, "cut\n");
                end else begin
                    // 3 clocks for 2 averages, and the pipeline's 12
                    if (k == 0 && i > (3 * n + 1) / 2 + 12) begin
                        errors = errors + 1;
                        if (errors < 10) $display("%0d averages took %0d clocks", n, i);
                    end
                    stalls = 0;
                    @(posedge clk) #1;
                    if (busy || req || writes != n) errors = errors + 1;
                    $fwrite(fo, "%0d %0d", count, full);
                    repeat (4) @(posedge clk);
                    for (i = 0; i < n; i = i + 1) begin
                        #1 {r_req, r_addr} = {1'b1, i[AW-1:0]};
                        @(posedge clk) #1 r_req = 0;
                        repeat (2) @(posedge clk);
                        #1 if (!r_val) errors = errors + 1;
                        $fwrite(fo, " %h", rdata);
                        @(posedge clk);
                    end
                    $fwrite(fo, "\n");
                    #1;
                end
            end
        end
        $fclose(fo);
        if (errors != 0 || runs == 0) $display("FAIL avg: %0d errors in %0d runs", errors, runs);
        else $display("PASS avg (%0d runs)", runs);
        $finish;
    end
endmodule
