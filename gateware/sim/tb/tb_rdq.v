// readout and record_port alone: RD_POS writes and RD_DATA reads at any spacing, the grant withheld at random; the
// queue's words, place and counts are checked every clock against a memory that stands still. Last the memory alone, its
// words read and written at once.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_rdq;
    localparam AW = 8;
    reg clk = 0;
    always #4 clk = !clk;
    reg               rst = 1, wr = 0, rd_end = 0, we = 0;
    reg  [7:0]        wa = `R_RD_POS, ra = `R_RD_DATA;
    reg  [AW-1:0]     first = 0, waddr = 0;
    reg  [15:0]       wd = 0;
    reg  [15:0]       wdata = 0;
    wire [AW-1:0]     raddr, o_addr;
    wire [15:0]       rdata, rd;
    wire              o_req, o_gnt, o_val, d_gnt, d_val;
    reg               stall = 0, d_req = 0;
    reg  [AW-1:0]     d_addr = 0;
    record_mem #(.AW(AW)) mem (.clk(clk), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr), .rdata(rdata));
    readout #(.AW(AW)) out (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd(rd),
                            .first(first), .req(o_req), .addr(o_addr), .gnt(o_gnt), .val(o_val), .rdata(rdata));
    wire p_req = o_req && !stall;       // a stall: the port sees no request, readout no grant
    record_port #(.AW(AW)) port_r (.clk(clk), .c_req(1'b0), .c_addr({AW{1'b0}}),
                                   .a_req(p_req), .a_addr(o_addr), .a_gnt(o_gnt), .a_val(o_val),
                                   .b_req(d_req), .b_addr(d_addr), .b_gnt(d_gnt), .b_val(d_val), .a_mask({AW{1'b1}}),
                                   .a_base({AW{1'b0}}), .b_mask({AW{1'b1}}), .b_base({AW{1'b0}}), .raddr(raddr));

    reg               h_we = 0;                 // a memory of its own for the last part
    reg  [AW-1:0]     h_wa = 0, h_ra = 0;
    reg  [15:0]       h_wd = 0, h_copy [0:(1 << AW) - 1], h_want;
    wire [15:0]       h_out;
    integer           h_bad = 0, h_hits = 0;
    record_mem #(.AW(AW)) mem2 (.clk(clk), .we(h_we), .waddr(h_wa), .wdata(h_wd), .raddr(h_ra), .rdata(h_out));

    reg  [15:0]   shadow [0:(1 << AW) - 1];
    reg  [AW-1:0] head, base, mpos, i0, i1;
    reg           have = 0, armed = 0, mraw = 0;
    integer inv, bad0, bad1, badpos, dead, quiet, sets, moves, m0, drops, errors;
    integer lat1max, lat2max, since_set, got1, got2, a_run, a_runmax, underflow, stall_pct, p_set, p_move, spacing;
    wire set = wr && wa == `R_RD_POS;
    wire move = rd_end && ra == `R_RD_DATA;
    task zero;
        begin
            {inv, bad0, bad1, badpos, dead, quiet, sets, moves, m0, drops} = 0;
            {lat1max, lat2max, since_set, got1, got2, a_run, a_runmax, underflow} = 0;
        end
    endtask
    always @(posedge clk) if (armed) begin
        if (out.cnt > 2 || out.cnt + out.fly > 2) inv = inv + 1;
        if (out.fly == 0 && out.got) underflow = underflow + 1;
        i0 = base + head;
        i1 = base + head + 1'b1;
        if (have && out.cnt >= 1 && out.e0 !== shadow[i0]) bad0 = bad0 + 1;
        if (have && out.cnt == 2 && out.e1 !== shadow[i1]) bad1 = bad1 + 1;
        if (have && (out.pos !== mpos || out.raw !== mraw)) badpos = badpos + 1;
        if (out.val && out.g3 != out.gen) drops = drops + 1;
        a_run = o_gnt ? a_run + 1 : 0;
        if (a_run > a_runmax) a_runmax = a_run;
        if (have) begin
            since_set = since_set + 1;
            if (!got1 && out.cnt >= 1) begin
                got1 = 1;
                if (since_set > lat1max) lat1max = since_set;
            end
            if (!got2 && out.cnt == 2) begin
                got2 = 1;
                if (since_set > lat2max) lat2max = since_set;
            end
        end
        if (set) begin
            sets = sets + 1;
            head = wd[AW-1:0];
            base = wd[15] ? {AW{1'b0}} : first;         // an address of the memory
            mpos = wd[AW-1:0];
            mraw = wd[15];
            have = 1;
            since_set = 0;
            got1 = 0;
            got2 = 0;
        end else if (move) begin
            moves = moves + 1;
            if (out.cnt != 0) mpos = mpos + 1'b1;
            if (out.cnt == 0) m0 = m0 + 1;      // a read that found the queue empty
            if (out.cnt != 0) head = head + 1'b1;
            got2 = 1;           // only the fill after a set is timed
        end
        quiet = (set || move || stall || rst) ? 0 : quiet + 1;
        if (have && quiet > 8 && out.cnt != 2) dead = dead + 1;
    end

    integer n, r, since;
    task run(input integer clocks);
        begin
            since = 1000;
            for (n = 0; n < clocks; n = n + 1) begin
                @(posedge clk) #1;
                wr = 0;
                rd_end = 0;
                since = since + 1;
                if (since >= spacing) begin
                    r = $urandom % 1000;
                    if (r < p_set) begin
                        wr = 1;
                        wd = $urandom;
                        first = $urandom;
                        since = 0;
                        if ($urandom % 8 == 0) rd_end = 1;      // a read ending in the same clock
                    end else if (r < p_set + p_move) begin
                        rd_end = 1;
                        since = 0;
                    end
                end
                stall = ($urandom % 100) < stall_pct;
                d_req = $urandom;
                d_addr = $urandom;
            end
            @(posedge clk) #1;      // the last access is seen before the lines rest
            wr = 0;
            rd_end = 0;
            stall = 0;
            repeat (12) @(posedge clk);
            #1;
        end
    endtask
    task report(input [255:0] what, input need_drops);
        begin
            if (inv + bad0 + bad1 + badpos + underflow + dead != 0 || (need_drops && drops == 0) || moves < 1000) begin
                $display("FAIL rdq: %0s: %0d sets, %0d reads; wrong e0 %0d, e1 %0d, pos %0d; count rule broken %0d,",
                         what, sets, moves, bad0, bad1, badpos, inv);
                $display("    word with none awaited %0d, stuck %0d; dropped by the tag %0d", underflow, dead, drops);
                errors = errors + 1;
            end
        end
    endtask

    integer k, rlen;
    initial begin
        zero;
        errors = 0;
        if (!$value$plusargs("rst=%d", rlen)) rlen = 37;
        for (k = 0; k < (1 << AW); k = k + 1) begin
            @(posedge clk) #1;
            we = 1;
            waddr = k;
            wdata = $urandom;
            shadow[k] = wdata;
        end
        @(posedge clk) #1 we = 0;
        // reset of any length, then RD_DATA with no RD_POS
        rst = 1;
        repeat (rlen) @(posedge clk);
        #1 rst = 0;
        repeat (10) @(posedge clk);
        #1 if (out.pos !== 0 || rd !== shadow[0]) begin
            $display("FAIL rdq: after a reset of %0d clocks RD_POS %0d, RD_DATA %h; word 0 is %h", rlen, out.pos, rd,
                     shadow[0]);
            errors = errors + 1;
        end
        armed = 1;
        // the bus's pace: 14 clocks or more between accesses
        {p_set, p_move, spacing, stall_pct} = {32'd15, 32'd60, 32'd14, 32'd0};
        run(100000);
        report("bus pace, no stall", 0);
        // At the bus's pace: first word 5 clocks after RD_POS, both by 6, never two grants in a row more, never empty
        if (lat1max > 5 || lat2max > 6 || a_runmax > 2 || m0 != 0) begin
            $display("FAIL rdq: bus pace: first word after %0d clocks, both after %0d, %0d grants in a row, %0d empty",
                     lat1max, lat2max, a_runmax, m0);
            errors = errors + 1;
        end
        zero;
        {p_set, p_move, spacing, stall_pct} = {32'd100, 32'd300, 32'd0, 32'd0};
        run(100000);
        report("any pace, no stall", 0);
        zero;
        {p_set, p_move, spacing, stall_pct} = {32'd250, 32'd500, 32'd0, 32'd0};
        run(100000);
        report("dense, no stall", 1);
        zero;
        {p_set, p_move, spacing, stall_pct} = {32'd100, 32'd300, 32'd0, 32'd40};
        run(100000);
        report("any pace, stalls 40 %", 1);
        zero;
        {p_set, p_move, spacing, stall_pct} = {32'd15, 32'd60, 32'd14, 32'd40};
        run(100000);
        report("bus pace, stalls 40 %", 0);
        zero;
        {p_set, p_move, spacing, stall_pct} = {32'd15, 32'd60, 32'd14, 32'd85};
        run(100000);
        report("bus pace, stalls 85 %", 1);
        // a reset of one clock in the middle of traffic, no RD_POS after it
        zero;
        {p_set, p_move, spacing, stall_pct} = {32'd0, 32'd100, 32'd0, 32'd0};
        for (k = 0; k < 2000; k = k + 1) begin
            @(posedge clk) #1;
            wr = 1;
            wd = $urandom;
            @(posedge clk) #1 wr = 0;
            repeat (8) @(posedge clk);
            #1 rd_end = 1;
            @(posedge clk) #1 rd_end = 0;
            repeat ($urandom % 5) @(posedge clk);
            #1 rst = 1;
            have = 0;
            repeat (1 + k % 3) @(posedge clk);
            #1 rst = 0;
            repeat (20) @(posedge clk);
            if (out.cnt != 2 || out.fly != 0) dead = dead + 1;
        end
        if (dead != 0 || inv != 0) begin
            $display("FAIL rdq: a reset of 1 to 3 clocks after a read left the counts wrong %0d times of 2000", dead);
            errors = errors + 1;
        end
        // 12 words in three blocks, written and read in every clock: a word read as it is written is the new one
        for (k = 0; k < 200000; k = k + 1) begin
            @(posedge clk) #1;
            if (k >= 1000 && h_out !== h_want) h_bad = h_bad + 1;
            if (h_we && h_wa == h_ra) h_hits = h_hits + 1;
            if (h_we) h_copy[h_wa] = h_wd;
            h_want = h_copy[h_ra];
            h_we = $urandom % 4 != 0;
            {h_wa, h_ra} = {2'd0, 2'($urandom % 3), 2'd0, 2'($urandom), 2'd0, 2'($urandom % 3), 2'd0, 2'($urandom)};
            h_wd = $urandom;
        end
        if (h_bad != 0 || h_hits < 1000) begin
            $display("FAIL rdq: %0d of 200000 words read from under writes wrong, %0d at the word written", h_bad, h_hits);
            errors = errors + 1;
        end
        if (errors == 0) $display("PASS rdq (%0d words read as they were written)", h_hits);
        $finish;
    end
endmodule
