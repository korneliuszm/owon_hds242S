// Segments: runs of captures into slots of the whole record, each with its table entry. run.py makes random runs and
// checks every segment held, its entry and what was read while it ran (sim/acq_model.py). Here: passes and the capture
// keep apart, SEG_SHOW shows what was asked, the refusals.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_seg;
    localparam AW = 15;
    localparam [AW-1:0] ALL = {AW{1'b1}};
    reg clk = 0, rst = 1;
    always #4 clk = !clk;
    reg               wr = 0, rd_end = 0, rd_busy = 0, p_busy = 0, x_req = 0, x_rec = 0, playing = 0, pass_on = 0;
    reg      [7:0]    wa = 0, ra = 0;
    reg      [15:0]   wd = 0, s = 0;
    reg      [AW-1:0] p_mask = 0, p_base = 0, x_addr = 0;
    wire              we, r_ok, r_new, w_begin, placed, x_gnt, x_val, b_gnt, b_val;
    wire     [AW-1:0] waddr, first, rec_mask, rec_base, w_mask, w_base, raddr;
    wire     [AW:0]   r_len;
    wire     [15:0]   wdata, rdata, rd;
    wire signed [10:0] place;
    acquire #(.AW(AW)) acq (.clk(clk), .gen_cycle(1'b0), .v_gnt(1'b0), .v_val(1'b0), .rdata(16'd0),
                            .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd_busy(rd_busy),
                            .p_busy(p_busy), .p_mask(p_mask), .p_base(p_base), .rd(rd), .s_a(s[7:0]), .s_b(s[15:8]),
                            .we(we), .waddr(waddr), .wdata(wdata), .first(first), .rec_ok(r_ok), .rec_mask(rec_mask),
                            .rec_base(rec_base), .rec_len(r_len), .rec_new(r_new), .w_begin(w_begin), .w_mask(w_mask),
                            .w_base(w_base), .rec_place(place), .rec_placed(placed));
    record_mem #(.AW(AW)) mem (.clk(clk), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr), .rdata(rdata));
    // Readout's side reads raw addresses, or the shown record's
    record_port #(.AW(AW)) port_r (.clk(clk), .c_req(1'b0), .c_addr({AW{1'b0}}),
                                   .a_req(x_req), .a_addr(x_addr), .a_gnt(x_gnt), .a_val(x_val),
                                   .b_req(1'b0), .b_addr({AW{1'b0}}), .b_gnt(b_gnt), .b_val(b_val),
                                   .a_mask(x_rec ? rec_mask : ALL), .a_base(x_rec ? rec_base : {AW{1'b0}}),
                                   .b_mask(ALL), .b_base({AW{1'b0}}), .raddr(raddr));
    wire integer      m_wrong, m_hits;        // words read unlike the memory's; reads at a word being written
    record_watch #(.AW(AW)) watch (.clk(clk), .asked(x_gnt), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr),
                                   .rdata(rdata), .wrong(m_wrong), .hits(m_hits));
    integer n = 0, len = 1, errors = 0, begins = 0, news = 0, passes = 0, held_up = 0, complete = 0;
    integer begin_at [0:4095];
    reg [15:0] raw [0:65535];
    always @(posedge clk) begin
        #0.5 s = playing ? raw[n < len ? n : len - 1] : 16'h0000;
        if (playing) n = n + 1;
    end
    task bad(input [8*48:1] what);
        begin
            errors = errors + 1;
            if (errors < 12) $display("FAIL seg: %0s (%0t)", what, $time);
        end
    endtask
    always @(negedge clk) if (!rst) begin
        if (w_begin) begin
            begin_at[begins] = n;
            begins = begins + 1;
        end
        if (r_new) news = news + 1;
        if (acq.waiting) held_up = held_up + 1;
        // SEG_COUNT holds every complete segment before the next capture writes a word, unlike ACQ_RECORDS
        if (acq.begin_now && !acq.cont) complete = 0;
        if (acq.ready && !acq.ready_d && acq.seg) complete = complete + 1;
        if (we && acq.seg && acq.run && (acq.segs != complete || acq.ent_end)) bad("SEG_COUNT late");
        // what a pass reads is not written, and no entry is in a slot
        if (p_busy && we && ((waddr ^ p_base) & ~p_mask) == 0) bad("written under a pass");
        if (we && acq.seg && acq.run && ((waddr ^ w_base) & ~w_mask) != 0) bad("written outside its slot");
    end
    always @(posedge clk) #1        // a pass takes the record shown and keeps its region for a while
        if (!p_busy) begin
            if (pass_on && r_ok && $unsigned($random) % 40 == 0) begin
                {p_busy, p_mask, p_base} = {1'b1, rec_mask, rec_base};
                passes = passes + 1;
            end
        end else if ($unsigned($random) % 300 == 0 || !r_ok) p_busy = 0;

    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #1 {wr, wa, wd} = {1'b1, a, d};
            @(posedge clk) #1 wr = 0;
        end
    endtask
    task get(input [7:0] a, output [15:0] v);          // a read as the bus makes it, its end included
        begin
            @(posedge clk) #1 {ra, rd_busy} = {a, 1'b1};
            repeat (2 + $unsigned($random) % 4) @(posedge clk);
            #1 v = rd;
            @(posedge clk) #1 rd_end = 1;
            @(posedge clk) #1 {rd_end, rd_busy} = 2'b00;
            repeat (2) @(posedge clk);
        end
    endtask
    reg  [15:0] buff [0:8207];
    task fetch(input rec, input [AW-1:0] from, input [AW-1:0] mask, input integer count, input integer to);
        integer i, got;         // count words from an address on, wrapping in mask, one a clock
        begin
            x_rec = rec;
            got = 0;
            for (i = 0; got < count; i = i + 1) begin
                @(posedge clk) #1;
                if (x_val) begin
                    buff[to + got] = rdata;
                    got = got + 1;
                end
                x_req = i < count;
                x_addr = (from & ~mask) | ((from + i[AW-1:0]) & mask);
            end
            x_req = 0;
            repeat (4) @(posedge clk);
        end
    endtask
    reg [15:0] w, d0, d1, c0, c1, entry0;
    reg [1023:0] name;
    integer    fi, fo, got, i, j, k, words, setup, stop_at, forces, nf, f_at [0:63], set [0:15], runs = 0, slots, sw;
    integer    count0, count1, age, sl, was, asked = -1, asked_n = 0;
    reg [AW-1:0] smask;
    task segment(input integer slot_, input integer at);        // its entry and its words into buff
        begin
            fetch(0, {ALL, ~slot_[7:0], 3'd0}, ALL, 8, at);
            smask = sw - 1;
            fetch(0, slot_ * sw + (buff[at] & smask), smask, words, at + 8);
        end
    endtask
    task stop;
        begin
            write(`R_ACQ_CMD, 16'd2);
            repeat (30) @(posedge clk);
        end
    endtask
    initial begin
        if (!$value$plusargs("cases=%s", name)) $finish;
        fi = $fopen(name, "r");
        if (!$value$plusargs("out=%s", name)) $finish;
        fo = $fopen(name, "w");
        repeat (4) @(posedge clk);
        #1 rst = 0;
        // mode div pre post delay trigger level hysteresis T1 holdoff count shift setup, the stop, the signal, the forces
        while ($fscanf(fi, "%d", set[0]) == 1) begin
            for (i = 1; i < 16; i = i + 1) got = $fscanf(fi, "%d", set[i]);
            {setup, stop_at, len, nf} = {set[12], set[13], set[14], set[15]};
            for (i = 0; i < nf; i = i + 1) got = $fscanf(fi, "%d", f_at[i]);
            for (i = 0; i < len; i = i + 1) got = $fscanf(fi, "%h", raw[i]);
            words = set[2] + set[3];
            slots = (setup & 255) + 1;
            sw = 128 << ((setup >> 8) & 7);
            pass_on = runs % 3 == 0;
            write(`R_ACQ_MODE, set[0]);
            write(`R_ACQ_DIV0, set[1]);
            write(`R_ACQ_PRE, set[2]);
            write(`R_ACQ_POST, set[3]);
            write(`R_ACQ_DELAY0, set[4]);
            write(`R_ACQ_WAIT0, 16'd10);                // Auto's own trigger would come at once: segments have none
            write(`R_ACQ_WAIT1, 16'd0);
            write(`R_TRG_MODE, set[5]);
            write(`R_TRG_LEVEL, set[6]);
            write(`R_TRG_HYST, set[7]);
            write(`R_TRG_T1_0, set[8]);
            write(`R_TRG_HOLD0, set[9]);
            write(`R_TRG_COUNT, set[10]);
            write(`R_ACQ_SHIFT, set[11]);
            write(`R_SEG_SETUP, setup);
            n = 0;
            playing = 1;
            begins = 0;
            asked = -1;
            write(`R_ACQ_CMD, 16'd1);
            write(`R_SEG_SETUP, 16'h0302);              // for the next run, not this one
            forces = 0;
            while (n < stop_at) begin
                if (forces < nf) begin
                    if (n == f_at[forces]) begin
                        write(`R_ACQ_CMD, 16'd4);
                        forces = forces + 1;
                    end else @(posedge clk) #2;
                end else if (nf == 0 && n + words + 200 < stop_at && $unsigned($random) % 64 == 0) begin
                    get(`R_SEG_DONE, d0);               // a read while it runs
                    get(`R_SEG_COUNT0, c0);
                    get(`R_SEG_COUNT1, c1);
                    count0 = {c1, c0};
                    age = $unsigned($random) % 4 == 0 ? slots - 2 : $unsigned($random) % 3;
                    if (d0[7:0] != 0 && age < d0[7:0]) begin
                        sl = (d0[15:8] + slots - age) % slots;
                        segment(sl, 0);
                        if ($random & 1) begin                          // not while it runs
                            write(`R_SEG_SHOW, sl);
                            if (acq.showing && (acq.kept != acq.n || acq.ring || acq.state != 3'd5)) bad("shown while it runs");
                            if (acq.showing) {asked, asked_n} = {sl, asked_n + 32'sd1};
                        end
                        get(`R_SEG_DONE, d1);
                        get(`R_SEG_COUNT0, c0);
                        get(`R_SEG_COUNT1, c1);
                        count1 = {c1, c0};
                        $fwrite(fo, "R %h %0d %0d %0d", d0, count0, count1, age);
                        for (i = 0; i < words + 8; i = i + 1) $fwrite(fo, " %h", buff[i]);
                        $fwrite(fo, "\n");
                    end else if (count0 != 0 || d0 != 0) if (d0[7:0] == 0) bad("SEG_DONE and SEG_COUNT disagree");
                    repeat ($unsigned($random) % 500) @(posedge clk);
                    #2;
                end else @(posedge clk) #2;
            end
            k = n;
            stop;
            playing = 0;
            pass_on = 0;
            p_busy = 0;
            get(`R_SEG_DONE, d0);
            get(`R_SEG_COUNT0, c0);
            get(`R_SEG_COUNT1, c1);
            $fwrite(fo, "B");
            for (i = 0; i < begins; i = i + 1) $fwrite(fo, " %0d", begin_at[i]);
            $fwrite(fo, "\nD %h %0d %0d\n", d0, {c1, c0}, k);
            if (r_ok !== (d0[7:0] != 0)) bad("a record shown of none, or none of some");
            // the newest, but once N are in another may be asked for
            if (d0[7:0] != 0 && rec_base !== (asked < 0 ? d0[15:8] : asked) * sw) bad("not the newest shown");
            for (j = 0; j < d0[7:0]; j = j + 1) begin
                sl = (d0[15:8] + slots - j) % slots;
                segment(sl, 0);
                $fwrite(fo, "S %0d", sl);
                for (i = 0; i < words + 8; i = i + 1) $fwrite(fo, " %h", buff[i]);
                $fwrite(fo, "\n");
                if (j < 3 || $unsigned($random) % 20 == 0) begin        // shown, and read as any record
                    was = news;
                    w = {d0[0], 4'd0, 11'd0 - j[10:0]};
                    write(`R_SEG_FIRST, buff[0]);
                    write(`R_SEG_PLACE, w);
                    write(`R_SEG_SHOW, sl);
                    repeat (4) @(posedge clk);
                    get(`R_ACQ_PLACE, c0);
                    if (news != was + 1 || c0 !== w || place !== w[10:0] || !placed || r_len != words)
                        bad("SEG_SHOW's place or record");
                    if (words <= 4096) begin
                        fetch(1, first, ALL, words, words + 8);
                        for (i = 0; i < words; i = i + 1)
                            if (buff[i + 8] !== buff[i + words + 8]) begin
                                bad("the segment shown reads differently");
                                i = words;
                            end
                    end
                end
            end
            $fwrite(fo, "E\n");
            // A refused start leaves them; what is wrong in it: N 240, N 1, no such slot, a record past it, roll, repeat
            was = begins;
            write(`R_SEG_SETUP, runs % 6 == 0 ? 16'h00F0 : runs % 6 == 1 ? 16'h0001 : runs % 6 == 2 ? 16'h0702 :
                                runs % 6 == 3 ? 16'h0002 : 16'h0602);
            write(`R_ACQ_MODE, runs % 6 == 4 ? 16'h0140 : runs % 6 == 5 ? 16'h0180 : 16'h0100);
            write(`R_ACQ_DIV0, 16'd1);
            write(`R_ACQ_PRE, 16'd9);
            write(`R_ACQ_POST, runs % 6 == 3 ? 16'd120 : 16'd100);
            write(`R_ACQ_DELAY0, 16'd0);
            write(`R_ACQ_CMD, 16'd1);
            repeat (20) @(posedge clk);
            get(`R_ACQ_STATUS, w);
            get(`R_SEG_DONE, d1);
            if (!w[5] || d1 !== d0 || begins != was) bad("not refused, or its segments gone");
            was = news;
            write(`R_SEG_SHOW, d0[15:8]);
            repeat (4) @(posedge clk);
            if (d0[7:0] != 0 && (news != was + 1 || rec_base !== d0[15:8] * sw || rec_mask !== sw - 1))
                bad("SEG_SHOW after a refused start");
            runs = runs + 1;
        end
        $fclose(fo);
        // No segments: a plain capture takes the memory, and SEG_SHOW then does nothing
        write(`R_ACQ_MODE, 16'h0010);
        write(`R_ACQ_CMD, 16'd1);
        repeat (400) @(posedge clk);
        get(`R_ACQ_STATUS, w);
        was = news;
        write(`R_SEG_SHOW, 16'd1);
        repeat (4) @(posedge clk);
        if (!w[3] || news != was || rec_base != 0) bad("SEG_SHOW with another record");
        $display("%0d words read as they were written, %0d words wrong", m_hits, m_wrong);
        if (m_wrong != 0) bad("a word read as it was written");
        if (errors == 0 && passes > 100 && held_up > 0)
            $display("PASS seg (%0d runs, %0d passes, %0d clocks held up, %0d shown without a stop)", runs, passes, held_up,
                     asked_n);
        else $display("FAIL seg: %0d errors, %0d passes, %0d clocks held up", errors, passes, held_up);
        $finish;
    end
endmodule
