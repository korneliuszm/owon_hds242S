// Today's firmware sees no change of CIC2: the capture without cic.v and the design's take the same samples and the same
// register writes, ACQ_SHIFT's as today's (the shift alone, or never written), and must write and answer the same.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_mean;
    localparam AW = 8;
    reg clk = 0;
    always #4 clk = !clk;
    reg         rst = 1, wr = 0;
    reg  [7:0]  wa = 0, ra = 0;
    reg  [15:0] wd = 0, s = 0;
    wire [15:0] rd [0:1], wdata [0:1];
    wire        we [0:1], ok [0:1];
    wire [AW-1:0] waddr [0:1], first [0:1];
    wire [AW:0] len [0:1];
    wire [8:0]  unit [0:1];

    genvar g;
    generate for (g = 0; g < 2; g = g + 1) begin : form
        acquire #(.AW(AW), .ORDERS(g == 0 ? 3'd1 : `FH_HIRES_ORDERS)) acq (
            .clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(1'b0), .rd_busy(1'b0), .gen_cycle(1'b0),
            .p_busy(1'b0), .p_mask({AW{1'b1}}), .p_base({AW{1'b0}}), .rd(rd[g]), .s_a(s[7:0]), .s_b(s[15:8]),
            .we(we[g]), .waddr(waddr[g]), .wdata(wdata[g]), .first(first[g]), .rec_ok(ok[g]), .rec_len(len[g]),
            .rec_unit(unit[g]), .v_gnt(1'b0), .v_val(1'b0), .rdata(16'd0));
        // Every word it writes, in its order
        reg [AW+15:0] log [0:65535];
        integer       n = 0;
        always @(posedge clk) if (we[g]) begin
            log[n] <= {waddr[g], wdata[g]};
            n <= n + 1;
        end
    end endgenerate

    integer count = 600, bad = 0, runs = 0, words = 0, clipped = 0, amp = 255, i, k, t, fmt, div, total, pre, shift, full;
    reg     hires;
    reg [1:0] dc;                               // both channels at a rail, B at either: sums that clip
    always @(posedge clk) #1 s = dc[1] ? {{8{!dc[0]}} ^ 8'h7F, 8'h7F} : {8'($signed($random) % amp), 8'($signed($random) % amp)};

    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #1 {wr, wa, wd} = {1'b1, a, d};
            @(posedge clk) #1 wr = 0;
        end
    endtask
    task same(input [7:0] a);                   // a register reads the same in both
        begin
            ra = a;
            repeat (3) @(posedge clk);
            #1 if (rd[0] !== rd[1]) begin
                bad = bad + 1;
                if (bad < 10) $display("FAIL mean: run %0d, register %h: %h, %h with CIC2", runs, a, rd[0], rd[1]);
            end
        end
    endtask

    initial begin
        dc = 0;
        if ($test$plusargs("short")) count = 120;
        repeat (5) @(posedge clk);
        #1 rst = 0;
        same(`R_ACQ_SHIFT);
        if (rd[1] !== 16'd0) bad = bad + 1;
        for (runs = 0; runs < count; runs = runs + 1) begin
            fmt = $urandom % 3;
            hires = runs < 40 || $urandom % 8 != 0;
            div = $urandom % 3 == 0 ? 100 + $urandom % 600 : 1 + $urandom % 20;
            total = div > 99 ? 32 : 2 * (4 + $urandom % 125);
            pre = 2 * ($urandom % (total / 2));
            full = $clog2(div * (fmt == 1 ? 1 : 2)) > 8 ? $clog2(div * (fmt == 1 ? 1 : 2)) - 8 : 0;
            i = $urandom % 4;                      // one in four clips where the window is long
            shift = i == 0 ? 0 : i == 1 ? $urandom % 32 : full;
            amp = $urandom % 2 == 0 ? 128 : 1 + $urandom % 127;
            dc = $urandom % 2 == 0 ? 2 + $urandom % 2 : 0;
            for (k = 0; k < 2; k = k + 1) @(posedge clk);
            form[0].n = 0;
            form[1].n = 0;
            write(`R_ACQ_MODE, fmt | ($urandom & 1) << 3 | 16 | hires << 5);
            write(`R_ACQ_DIV0, div);
            write(`R_ACQ_PRE, pre);
            write(`R_ACQ_POST, total - pre);
            write(`R_ACQ_WAIT0, $urandom % 500);
            write(`R_ACQ_WAIT1, 16'd0);
            write(`R_TRG_MODE, $urandom & 7);
            write(`R_TRG_LEVEL, $urandom % 100);
            if (runs >= 40) write(`R_ACQ_SHIFT, shift);
            write(`R_ACQ_CMD, 16'd1);
            ra = `R_ACQ_STATUS;
            repeat (4) @(posedge clk);
            for (t = 0; t < 900000 && !(rd[0][3] && rd[1][3]); t = t + 1) @(posedge clk);
            if (t == 900000) begin
                $display("FAIL mean: run %0d didn't end: %h, %h", runs, rd[0], rd[1]);
                $finish;
            end
            repeat (60) @(posedge clk);
            same(`R_ACQ_STATUS);
            same(`R_ACQ_SHIFT);
            same(`R_ACQ_FRAC);
            same(`R_ACQ_SUB0);
            same(`R_ACQ_SUB1);
            same(`R_ACQ_COUNT0);
            same(`R_ACQ_PLACE);
            same(`R_ACQ_RECORDS);
            if (first[0] !== first[1] || len[0] !== len[1] || unit[0] !== unit[1] || ok[1] !== 1'b1 ||
                form[0].n != form[1].n || form[0].n < total) begin
                bad = bad + 1;
                if (bad < 10) $display("FAIL mean: run %0d: %0d words, %0d with CIC2", runs, form[0].n, form[1].n);
            end
            for (i = 0; i < form[0].n; i = i + 1) begin
                if (form[0].log[i] !== form[1].log[i]) begin
                    bad = bad + 1;
                    if (bad < 10) $display("FAIL mean: run %0d (format %0d, high resolution %0d, DIV %0d, shift %0d), word %0d: %h, %h with CIC2",
                                           runs, fmt, hires, div, shift, i, form[0].log[i], form[1].log[i]);
                end
                if (hires && (form[0].log[i][15:0] == 16'h7FFF || form[0].log[i][15:0] == 16'h8000)) clipped = clipped + 1;
            end
            words = words + form[0].n;
        end
        if (bad == 0 && clipped > 100)
            $display("PASS mean (%0d records, the first 40 with ACQ_SHIFT never written, %0d words, %0d of them clipped: the same with CIC2 in the design)",
                     count, words, clipped);
        else $display("FAIL mean: %0d differences, %0d words clipped", bad, clipped);
        $finish;
    end
endmodule
