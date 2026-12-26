// The capture with a small record (256 words), from its registers to the read-out words. run.py makes random settings
// and signals and checks every record against a model of its own (sim/acq_model.py); this only plays and writes down.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_acq;
    localparam AW = 8;
    reg clk, rst;
    initial clk = 0;
    always #4 clk = !clk;
    reg               wr, rd_end, rd_busy;
    reg        [7:0]  wa, ra;
    reg        [15:0] wd;
    reg        [15:0] s = 0;
    wire              we, r_ok, r_wrap;
    wire       [AW-1:0] waddr, first, raddr;
    wire       [8:0]  r_unit;
    wire              r_new;
    wire       [15:0] wdata, rdata, rd_acq, rd_rec;
    wire     [AW-1:0] r_mask, r_base;
    wire              r_split = !r_mask[AW-1], r_bank = r_base[AW-1];   // in a half, which
    acquire #(.AW(AW)) acq (.clk(clk), .gen_cycle(1'b0), .v_gnt(1'b0), .v_val(1'b0), .rdata(16'd0),
                            .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end),
                            .rd_busy(rd_busy), .p_busy(1'b0), .p_mask({AW{1'b1}}), .p_base({AW{1'b0}}), .rd(rd_acq),
                            .s_a(s[7:0]),
                            .s_b(s[15:8]), .we(we), .waddr(waddr), .wdata(wdata), .first(first),
                            .rec_ok(r_ok), .rec_mask(r_mask), .rec_base(r_base), .rec_wrap(r_wrap),
                            .rec_unit(r_unit), .rec_new(r_new));
    record_mem #(.AW(AW)) mem (.clk(clk), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr), .rdata(rdata));
    wire              o_req, o_gnt, o_val, d_gnt, d_val;
    wire     [AW-1:0] o_addr;
    reg               d_req;
    reg      [AW-1:0] d_addr;
    readout #(.AW(AW)) out (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end),
                            .rd(rd_rec), .first(first), .req(o_req), .addr(o_addr), .gnt(o_gnt), .val(o_val),
                            .rdata(rdata));
    record_port #(.AW(AW)) port_r (.clk(clk), .c_req(1'b0), .c_addr({AW{1'b0}}),
                                   .a_req(o_req), .a_addr(o_addr), .a_gnt(o_gnt), .a_val(o_val),
                                   .b_req(d_req), .b_addr(d_addr), .b_gnt(d_gnt), .b_val(d_val), .a_mask(r_mask),
                                   .a_base(r_base), .b_mask(r_mask), .b_base(r_base), .raddr(raddr));
    wire integer      m_wrong, m_hits;        // words read unlike the memory's; reads at a word being written
    record_watch #(.AW(AW)) watch (.clk(clk), .asked(o_gnt || d_gnt), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr),
                                   .rdata(rdata), .wrong(m_wrong), .hits(m_hits));

    // A second reader in the drawer's place, asking most clocks: each word must be the memory's, unless written lately
    reg  [15:0]   shadow [0:(1 << AW) - 1];
    integer       wtime [0:(1 << AW) - 1];
    integer       clk_n = 0, d_bad = 0, d_seen = 0, d_i, d_at [0:3], d_gnts = 0, d_vals = 0, d_held = 0;
    reg  [AW-1:0] d_q [0:3];
    initial begin
        for (d_i = 0; d_i < (1 << AW); d_i = d_i + 1) wtime[d_i] = 0;
        d_req = 0;
        d_addr = 0;
    end
    always @(posedge clk) begin
        clk_n <= clk_n + 1;
        if (we) begin
            shadow[waddr] <= wdata;
            wtime[waddr] <= clk_n;
        end
        if (d_gnt) d_gnts <= d_gnts + 1;
        if (d_val) d_vals <= d_vals + 1;
        if (d_req && !o_req && !d_gnt) d_held <= d_held + 1;    // a free clock not given
        if (d_gnt) begin
            d_q[0] <= r_split ? {r_bank, d_addr[AW-2:0]} : d_addr;     // as the port wraps it
            d_at[0] <= clk_n;
        end
        {d_q[1], d_q[2]} <= {d_q[0], d_q[1]};
        {d_at[1], d_at[2]} <= {d_at[0], d_at[1]};
        if (d_val && wtime[d_q[2]] != 0 && wtime[d_q[2]] + 4 < d_at[2]) begin
            d_seen <= d_seen + 1;
            if (rdata !== shadow[d_q[2]]) d_bad <= d_bad + 1;
        end
        if (!d_req || d_gnt) begin
            d_req  <= ($random & 7) != 0;
            d_addr <= $random;
        end
    end

    // The Nth count's registered compares, every clock of a capture: c at N, N-1, N-2
    integer    f_bad = 0;
    always @(posedge clk)
        if (acq.run && acq.trg_i.f !== {acq.trg_i.c == acq.trg_i.cn, acq.trg_i.c == acq.trg_i.nm1,
                                        acq.trg_i.c == acq.trg_i.nm2}) f_bad = f_bad + 1;

    reg [15:0] raw [0:65535];
    integer    n, len, play_n, fi, fo, got, i, cases, act, act_at, words, settings [0:20], mid [0:5], k;
    reg [15:0] prev [0:(1 << AW) - 1];      // the last complete record, as read
    reg        rd_acq_done;                 // this capture's record was read
    integer    prev_n = 0, p_at, p_pos, p_bad = 0, p_seen = 0;    // its words while it is kept
    integer    p_min;                       // reads of it that must happen (+kept, default 100)
    reg        playing;
    reg [1023:0] name;
    always @(posedge clk) begin                 // before the steps 1 ns after the edge: no race with playing and n
        #0.5 s = playing ? raw[n < len ? n : len - 1] : 16'h0000;
        if (playing) n = n + 1;
    end
    // A count in the shown record's points: the samples a high-resolution sum takes, below 256
    // to the filter's order
    integer    u_want, u_n, u_bad = 0, u_small = 0;
    always @(negedge clk) if (r_new && !rst) begin
        u_n = settings[1] * ((settings[0] & 3) == 1 ? 1 : 2);
        u_want = u_n;
        if (u_n < 256 && settings[17][9:8] > 0) u_want = u_want * u_n;
        if (u_n < 256 && settings[17][9:8] > 1) u_want = u_want * u_n;
        if (!settings[0][5] || u_want > 256) u_want = 256;
        if (r_unit !== u_want[8:0]) u_bad = u_bad + 1;
        if (u_want < 256) u_small = u_small + 1;
    end
    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #1;
            wr = 1;
            wa = a;
            wd = d;
            @(posedge clk) #1 wr = 0;
        end
    endtask
    task read(input [7:0] a);
        begin
            @(posedge clk) #1 ra = a;
            repeat (2) @(posedge clk);
            #1 $fwrite(fo, " %h", rd_acq | rd_rec);
        end
    endtask
    task get(input [7:0] a, output integer v);     // a read as the bus makes it, its end included
        begin
            @(posedge clk) #1 ra = a;
            rd_busy = 1;
            repeat (2) @(posedge clk);
            #1 v = rd_acq | rd_rec;
            @(posedge clk) #1 rd_end = 1;
            @(posedge clk) #1 {rd_end, rd_busy} = 2'b00;
            repeat (2) @(posedge clk);
        end
    endtask

    initial begin
        {wr, rd_end, rd_busy, playing, rst} = 5'b00001;
        {wa, ra, wd} = 0;
        n = 0;
        len = 1;
        play_n = 1;
        cases = 0;
        if (!$value$plusargs("cases=%s", name)) $finish;
        fi = $fopen(name, "r");
        if (!$value$plusargs("out=%s", name)) $finish;
        fo = $fopen(name, "w");
        if (!$value$plusargs("kept=%d", p_min)) p_min = 100;
        repeat (5) @(posedge clk);
        #1 rst = 0;
        // mode div pre post wait trigger level hysteresis, what to do (1 force, 2 stop, 3 stop once done) and when, the
        // signal's length, level 2, condition, T1, T2, holdoff, count, high resolution's shift, roll's mid-run read,
        // the delay, the samples to play (the last held from the signal's end on)
        while ($fscanf(fi, "%d", settings[0]) == 1) begin
            for (i = 1; i < 21; i = i + 1) got = $fscanf(fi, "%d", settings[i]);
            len = settings[10];
            play_n = settings[20];
            for (i = 0; i < len; i = i + 1) got = $fscanf(fi, "%h", raw[i]);
            act = settings[8];
            act_at = settings[9];
            words = settings[2] + settings[3];
            write(`R_ACQ_MODE, settings[0]);
            write(`R_ACQ_DIV0, settings[1] & 65535);
            write(`R_ACQ_DIV1, settings[1] >> 16);
            write(`R_ACQ_PRE, settings[2]);
            write(`R_ACQ_POST, settings[3]);
            write(`R_ACQ_DELAY0, settings[19] & 65535);
            write(`R_ACQ_DELAY1, settings[19] >> 16);
            write(`R_ACQ_WAIT0, settings[4] & 65535);
            write(`R_ACQ_WAIT1, settings[4] >> 16);
            write(`R_TRG_MODE, settings[5]);
            write(`R_TRG_LEVEL, settings[6]);
            write(`R_TRG_HYST, settings[7]);
            write(`R_TRG_LEVEL2, settings[11]);
            write(`R_TRG_COND, settings[12]);
            write(`R_TRG_T1_0, settings[13] & 65535);
            write(`R_TRG_T1_1, settings[13] >> 16);
            write(`R_TRG_T2_0, settings[14] & 65535);
            write(`R_TRG_T2_1, settings[14] >> 16);
            write(`R_TRG_HOLD0, settings[15] & 65535);
            write(`R_TRG_HOLD1, settings[15] >> 16);
            write(`R_TRG_COUNT, settings[16]);
            write(`R_ACQ_SHIFT, settings[17]);
            ra = `R_ACQ_STATUS;
            n = 0;
            playing = 1;
            write(`R_ACQ_CMD, 16'd1);
            // What is written now is for the next capture, not this one
            write(`R_ACQ_DIV0, 16'd3);
            write(`R_TRG_LEVEL, 16'd5);
            write(`R_TRG_COUNT, 16'd9);
            write(`R_ACQ_MODE, 16'd1);
            write(`R_TRG_MODE, settings[5] ^ 16'h0071);
            write(`R_TRG_HYST, 16'd3);
            write(`R_TRG_LEVEL2, settings[11] ^ 16'h0040);
            write(`R_TRG_COND, settings[12] ^ 16'd1);
            write(`R_TRG_T1_0, 16'd1);
            write(`R_TRG_T1_1, 16'd1);
            write(`R_TRG_T2_0, 16'd7);
            write(`R_TRG_HOLD0, 16'd9);
            write(`R_TRG_HOLD1, 16'd2);
            write(`R_ACQ_SHIFT, 16'd3);
            write(`R_ACQ_DELAY0, settings[19] ^ 16'h0005);
            write(`R_ACQ_DELAY1, 16'h0001);
            repeat (4) @(posedge clk);
            for (i = 0; i < 6; i = i + 1) mid[i] = 0;
            // a record that fits half the ring keeps the last one, if it did too, until it is complete
            p_at = prev_n != 0 && words <= (1 << (AW - 1)) && !settings[0][6] ? 20 + $urandom % 400 : -1;
            while (n < play_n && !rd_acq[3] && !rd_acq[5] && !(act == 2 && n > act_at + 8)) begin
                if ((act == 1 || act == 2) && n == act_at) write(`R_ACQ_CMD, act == 1 ? 16'd4 : 16'd2);
                else if (settings[18] != 0 && n == settings[18]) begin
                    // Roll, read as the firmware will: the count, low half first, then the four words before it
                    get(`R_ACQ_COUNT0, mid[0]);
                    get(`R_ACQ_COUNT1, k);
                    mid[0] = mid[0] | k << 16;
                    write(`R_RD_POS, (mid[0] - 4) & ((1 << AW) - 1));
                    repeat (9) @(posedge clk);
                    for (i = 1; i < 5; i = i + 1) get(`R_RD_DATA, mid[i]);
                    ra = `R_ACQ_STATUS;
                    repeat (3) @(posedge clk);
                // the detour takes about 50 clocks: not when a stop or force is due in them
                end else if (n == p_at && !((act == 1 || act == 2) && act_at > n && act_at < n + 64)) begin
                    p_pos = $urandom % prev_n;
                    write(`R_RD_POS, p_pos);
                    repeat (9) @(posedge clk);
                    for (i = 1; i < 5; i = i + 1) get(`R_RD_DATA, mid[i]);
                    get(`R_ACQ_STATUS, k);
                    if (!k[3]) begin                // still the last record's
                        for (i = 1; i < 5; i = i + 1)
                            if (p_pos + i - 1 < prev_n && mid[i][15:0] !== prev[p_pos + i - 1]) p_bad = p_bad + 1;
                        p_seen = p_seen + 1;
                    end
                    for (i = 1; i < 5; i = i + 1) mid[i] = 0;
                    ra = `R_ACQ_STATUS;
                    repeat (3) @(posedge clk);
                end else @(posedge clk);
                #2;
            end
            if (act == 3) write(`R_ACQ_CMD, 16'd2);     // a finished record stays
            $fwrite(fo, "%0d", cases);
            read(`R_ACQ_STATUS);
            read(`R_ACQ_FRAC);
            read(`R_ACQ_SUB1);
            read(`R_ACQ_SUB0);
            get(`R_ACQ_COUNT0, k);
            get(`R_ACQ_COUNT1, i);
            $fwrite(fo, " %h %h %0d", i[15:0], k[15:0], r_wrap);
            read(`R_ACQ_PLACE);
            if (settings[0][6]) $fwrite(fo, " %h %h %h %h %h", mid[0], mid[1][15:0], mid[2][15:0], mid[3][15:0],
                                       mid[4][15:0]);
            ra = `R_ACQ_STATUS;
            if (rd_acq === 16'hxxxx) $display("FAIL acq: unknown register");
            ra = `R_ACQ_STATUS;
            repeat (3) @(posedge clk);
            rd_acq_done = 0;
            #1 if (rd_acq[3] || settings[0][6]) begin   // roll: the ring as it stands
                rd_acq_done = 1;
                write(`R_RD_POS, 16'd0);
                repeat (9) @(posedge clk);
                for (i = 0; i < words; i = i + 1) begin
                    read(`R_RD_DATA);
                    prev[i] = rd_rec;
                    @(posedge clk) #1 rd_end = 1;
                    @(posedge clk) #1 rd_end = 0;
                    repeat (2) @(posedge clk);
                end
                read(`R_RD_POS);
                prev_n = settings[0][6] || words > (1 << (AW - 1)) ? 0 : words;
            end
            else if (settings[0][6] || words > (1 << (AW - 1))) prev_n = 0;    // refused or stopped: kept if it fit
            $fwrite(fo, "\n");
            playing = 0;
            if (!settings[0][6]) begin          // an auto trigger could still end it: stop, so the record kept is known
                write(`R_ACQ_CMD, 16'd2);
                get(`R_ACQ_STATUS, k);
                if (k[3] && !rd_acq_done) prev_n = 0;
                #1;                             // the phase every case ends in
            end
            cases = cases + 1;
        end
        $fclose(fo);
        if (f_bad != 0)
            $display("FAIL acq: the Nth count's compares wrong in %0d clocks", f_bad);
        else if (u_bad != 0 || u_small == 0)
            $display("FAIL acq: rec_unit wrong for %0d records, %0d below 256", u_bad, u_small);
        else if (p_bad != 0 || p_seen < p_min)
            $display("FAIL acq: the kept record: %0d words wrong in %0d reads", p_bad, p_seen);
        else if (m_wrong != 0 || m_hits < 100)
            $display("FAIL acq: %0d words read unlike the memory's, %0d reads at a word being written", m_wrong, m_hits);
        else if (d_bad != 0 || d_seen < 1000 || d_held != 0 || d_vals + 4 < d_gnts || d_vals > d_gnts)
            $display("FAIL acq: second reader: %0d of %0d words wrong; %0d grants, %0d words, %0d free clocks held",
                     d_bad, d_seen, d_gnts, d_vals, d_held);
        else $display("PASS acq (%0d words read as they were written, %0d captures played, the second reader checked %0d words, %0d reads of a kept record)",
                      m_hits, cases, d_seen, p_seen);
        $finish;
    end
endmodule
