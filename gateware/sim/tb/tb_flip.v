// acquire, record_port and traces together: records that change, or are written over, while a pass draws one. A pass
// draws only the record it took at go, and ends unshown only when a capture writes over it; ACQ_PRE/POST written
// during a capture leave its length alone; bit 6 tells of the record shown now. Constant samples: each record one row.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_flip;
    localparam AW = 10;
    reg clk = 0, rst = 1;
    always #4 clk = !clk;
    reg               wr = 0, frame = 0;
    reg      [7:0]    wa = 0, ra = `R_ACQ_STATUS;
    reg      [15:0]   wd = 0;
    reg signed [7:0]  s_a = 0, s_b = 0;
    wire              we, r_ok, r_one, r_hires, r_src, r_peak, r_new, w_begin, r_wrap;
    wire              r_placed;
    wire signed [10:0] r_place;
    wire     [AW:0]   r_len;
    wire     [AW-1:0] waddr, first, raddr, t_addr;
    wire     [15:0]   wdata, rdata, rd_acq, rd_trc, below;
    wire              t_req, t_gnt, t_val, o_gnt, o_val, p_busy;
    reg               o_req = 0;                // readout's side of the port, driven here
    reg               hold = 0;                 // the screen read-back is on
    reg      [AW-1:0] o_addr = 0;
    wire     [AW-1:0] r_mask, r_base, w_mask, w_base, p_mask, p_base;
    wire              r_split = !r_mask[AW-1], r_bank = r_base[AW-1], p_bank = p_base[AW-1];  // in a half, which
    acquire #(.AW(AW)) acq (.clk(clk), .gen_cycle(1'b0), .v_gnt(1'b0), .v_val(1'b0), .rdata(16'd0),
                            .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(1'b0), .rd_busy(1'b0),
                            .p_busy(p_busy), .p_mask(p_mask), .p_base(p_base), .rd(rd_acq), .s_a(s_a), .s_b(s_b),
                            .we(we), .waddr(waddr), .wdata(wdata), .first(first),
                            .rec_ok(r_ok), .rec_mask(r_mask), .rec_base(r_base), .rec_one(r_one),
                            .rec_hires(r_hires), .rec_src(r_src), .rec_peak(r_peak), .rec_len(r_len), .rec_new(r_new),
                            .rec_wrap(r_wrap), .w_begin(w_begin), .w_mask(w_mask), .w_base(w_base), .rec_place(r_place),
                            .rec_placed(r_placed));
    record_mem #(.AW(AW)) mem (.clk(clk), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr), .rdata(rdata));
    record_port #(.AW(AW)) port_r (.clk(clk), .c_req(1'b0), .c_addr({AW{1'b0}}),
                                   .a_req(o_req), .a_addr(o_addr), .a_gnt(o_gnt), .a_val(o_val),
                                   .b_req(t_req), .b_addr(t_addr), .b_gnt(t_gnt), .b_val(t_val), .a_mask(r_mask),
                                   .a_base(r_base), .b_mask(p_mask), .b_base(p_base), .raddr(raddr));
    wire integer      m_wrong, m_hits;        // words read unlike the memory's; reads at a word being written
    record_watch #(.AW(AW)) watch (.clk(clk), .asked(o_gnt || t_gnt), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr),
                                   .rdata(rdata), .wrong(m_wrong), .hits(m_hits));
    traces #(.AW(AW)) trc (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(1'b0), .rd(rd_trc),
                           .frame(frame),
                           .x(9'd0), .y(8'd0), .on(1'b1), .sx(9'd0), .sy(8'd0), .s_below(), .hold(hold), .c_ch1(16'd1),
                           .c_ch2(16'd2), .c_dot(16'd4), .c_edge(16'd3), .c_ref(16'd5),
                           .first(first), .shown(r_ok), .r_mask(r_mask), .r_base(r_base), .rec_new(r_new),
                           .rec_place(r_place), .rec_placed(r_placed), .more(1'b1),
                           .w_begin(w_begin), .w_mask(w_mask), .w_base(w_base), .p_busy(p_busy), .p_mask(p_mask),
                           .p_base(p_base), .len(r_len), .wrap(r_wrap), .one(r_one), .hires(r_hires), .peak(r_peak),
                           .src(r_src),
                           .req(t_req),
                           .addr(t_addr), .gnt(t_gnt), .val(t_val), .rdata(rdata), .below(below));

    integer errors = 0, dones = 0, news = 0, begins = 0, begins_busy = 0, waited = 0;
    reg     waiting_d = 0;
    always @(posedge clk) begin
        if (trc.swap) dones <= dones + 1;
        if (acq.waiting && !waiting_d) waited <= waited + 1;
        waiting_d <= acq.waiting;
        if (r_new) news <= news + 1;
        if (w_begin) begins <= begins + 1;
        if (w_begin && trc.busy) begins_busy <= begins_busy + 1;
    end
    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #1 {wr, wa, wd} = {1'b1, a, d};
            @(posedge clk) #1 wr = 0;
        end
    endtask
    task pulse;
        begin
            @(posedge clk) #1 frame = 1;
            @(posedge clk) #1 frame = 0;
        end
    endtask
    // One word through readout's side of the port, as readout reads the shown record
    task rd_a(input [AW-1:0] ad, output [15:0] w);
        begin
            @(posedge clk) #1 {o_req, o_addr} = {1'b1, ad};
            @(posedge clk) #1 o_req = 0;
            while (!o_val) @(posedge clk) #1;
            w = rdata;
        end
    endtask
    task wait_pass;
        begin
            repeat (4) @(posedge clk);
            while (trc.busy || trc.drain) @(posedge clk);
            repeat (2) @(posedge clk);
        end
    endtask
    task ctrl(output [15:0] v);
        begin
            @(posedge clk) #1 ra = `R_TRACE_CTRL;
            repeat (2) @(posedge clk);
            #1 v = rd_trc;
            ra = `R_ACQ_STATUS;
        end
    endtask
    // CH1's entries in the shown bank: every one {top, bottom} = row - 1, row + 1 (the pen)
    task check(input [8*48:1] what, input [7:0] row);
        integer i, bad;
        reg [15:0] e;
        begin
            bad = 0;
            for (i = 0; i < 300; i = i + 1) begin
                e = trc.layer.front ? trc.layer.a1[i] : trc.layer.a0[i];
                if (e !== {row - 8'd1, row + 8'd1}) begin
                    if (bad == 0) $display("FAIL flip: %0s: x %0d rows %0d-%0d, not %0d-%0d", what, 11 + i, e[15:8],
                                           e[7:0], row - 1, row + 1);
                    bad = bad + 1;
                end
            end
            if (bad != 0) errors = errors + 1;
        end
    endtask
    task capture(input signed [7:0] a, input [15:0] mode, input [15:0] post);
        begin
            s_a = a;
            s_b = 8'sd20;
            write(`R_ACQ_MODE, mode);
            write(`R_ACQ_DIV0, 16'd1);
            write(`R_ACQ_PRE, 16'd0);
            write(`R_ACQ_POST, post);
            write(`R_ACQ_CMD, 16'd1);
            write(`R_ACQ_CMD, 16'd4);
        end
    endtask
    task complete;
        begin
            repeat (20) @(posedge clk);
            while (!rd_acq[3]) @(posedge clk);
            repeat (4) @(posedge clk);
        end
    endtask
    // ACQ_CMD start with a frame i clocks after it, so the capture's begin may meet the pass's start; another k on
    task capture_go(input integer i, input integer k);
        begin
            fork
                write(`R_ACQ_CMD, 16'd1);
                begin
                    repeat (i) @(posedge clk);
                    pulse;
                    repeat (k - 1) @(posedge clk);
                    pulse;
                end
            join
        end
    endtask
    integer d0, n0, b0, i, k;
    initial begin                               // a hang says where it is, not only that run.py's timeout came
        #40000000 $display("FAIL flip: still running at 40 ms: state %0d, busy %b", acq.state, trc.busy);
        $finish;
    end
    reg [AW-1:0] f0;
    reg [15:0] v;
    initial begin
        repeat (4) @(posedge clk);
        #1 rst = 0;
        repeat (4) @(posedge clk);
        write(`R_TRACE_START0, 16'd0);
        write(`R_TRACE_START1, 16'd0);
        write(`R_TRACE_STEP, 16'h01B5);             // 512 points over 300 columns
        write(`R_TRACE_CTRL, 16'd3);
        // a record of +50 (row 69) in half 0
        capture(8'sd50, 16'd0, 16'd512);
        complete;
        pulse;
        wait_pass;
        check("record 1", 8'd69);
        // a record of -50 (row 169) into half 1, completing while a pass on record 1 runs: that pass is record 1's
        capture(-8'sd50, 16'd0, 16'd512);
        repeat (200) @(posedge clk);
        {d0, n0} = {dones, news};
        pulse;
        while (!r_new) @(posedge clk);
        repeat (2) @(posedge clk);
        if (!trc.busy || p_bank == r_bank) begin
            $display("FAIL flip: no pass on half %0d while record 2 is shown in half %0d", p_bank, r_bank);
            errors = errors + 1;
        end
        rd_a(first + 10'd5, v);
        if (v[7:0] !== 8'hCE) begin
            $display("FAIL flip: readout read %h during the pass on record 1, not record 2's (+-50: CE)", v);
            errors = errors + 1;
        end
        wait_pass;
        if (news != n0 + 1 || dones != d0 + 1) begin
            $display("FAIL flip: %0d records in during the pass (want 1), %0d passes shown (want 1)", news - n0,
                     dones - d0);
            errors = errors + 1;
        end
        check("the pass during which record 2 came", 8'd69);
        ctrl(v);
        if (v[6]) begin
            $display("FAIL flip: bit 6 says drawn, but only the record before is on the screen");
            errors = errors + 1;
        end
        pulse;
        wait_pass;
        check("record 2", 8'd169);
        ctrl(v);
        if (!v[6]) begin
            $display("FAIL flip: record 2 drawn, but bit 6 is 0");
            errors = errors + 1;
        end
        // a pass on record 2; record 3 goes into half 0 (the pass goes on), record 4 would write half 1: it waits
        {d0, b0, n0} = {dones, begins_busy, waited};
        pulse;
        capture(8'sd20, 16'd0, 16'd16);
        complete;
        capture(-8'sd20, 16'd0, 16'd16);
        repeat (30) @(posedge clk);
        if (!trc.busy || acq.state != 3'd1) begin
            $display("FAIL flip: record 4 not waiting in PREP for the pass on record 2 (state %0d)", acq.state);
            errors = errors + 1;
        end
        complete;
        wait_pass;
        if (dones != d0 + 1 || begins_busy != b0 + 1 || waited != n0 + 1) begin
            $display("FAIL flip: %0d passes shown (want 1), %0d captures begun during it (want 1), %0d waited",
                     dones - d0, begins_busy - b0, waited - n0);
            errors = errors + 1;
        end
        check("the pass record 4 waited for", 8'd169);
        write(`R_TRACE_STEP, 16'h000C);             // 14 of its 16 points over 300 columns
        write(`R_TRACE_CTRL, 16'd3);
        pulse;
        wait_pass;
        check("record 4 (-20: row 139)", 8'd139);
        write(`R_TRACE_STEP, 16'h01B5);
        write(`R_TRACE_CTRL, 16'd3);
        // ACQ_POST written for the next capture while this one runs: the record keeps its 512 words
        s_a = 8'sd10;
        write(`R_ACQ_POST, 16'd512);
        write(`R_ACQ_CMD, 16'd1);
        write(`R_ACQ_POST, 16'd16);
        write(`R_ACQ_PRE, 16'd8);
        write(`R_ACQ_CMD, 16'd4);
        complete;
        if (r_len != 11'd512) begin
            $display("FAIL flip: ACQ_PRE and POST written during a capture of 512 words: its length %0d", r_len);
            errors = errors + 1;
        end
        pulse;
        wait_pass;
        check("that record (+10: row 109)", 8'd109);
        // roll begun in the clock a pass goes (the one cancel left), then a frame 1-8 clocks on: that pass starts clean
        // The record before fills the memory with the value roll writes, so only a stray write could change a row.
        for (k = 1; k <= 8; k = k + 1) begin
            capture(8'sd10, 16'd0, 16'd1024);
            complete;
            write(`R_ACQ_MODE, 16'h0040);
            b0 = begins_busy;
            for (i = 0; i < 6 && begins_busy == b0; i = i + 1) begin
                d0 = dones;
                capture_go(i, k);
                wait_pass;
            end
            if (begins_busy == b0 || dones != d0 + 1) begin
                $display("FAIL flip: %0d begins met a pass's start, %0d passes then shown (want 1, 1)",
                         begins_busy - b0, dones - d0);
                errors = errors + 1;
            end
            check("a pass going just after a cancelled one", 8'd109);
        end
        // run mode: captures back to back, a frame every 3,000 clocks: every pass is shown
        {d0, b0} = {dones, begins_busy};
        fork
            repeat (12) begin
                pulse;
                repeat (2998) @(posedge clk);
            end
            repeat (12) begin
                capture(8'sd30, 16'd0, 16'd512);
                complete;
            end
        join
        wait_pass;
        if (dones - d0 < 12 || begins_busy != b0) begin
            $display("FAIL flip: run mode: %0d of 12 passes shown, %0d captures begun during one", dones - d0,
                     begins_busy - b0);
            errors = errors + 1;
        end
        // the screen read-back on: no pass starts
        hold = 1;
        pulse;
        repeat (8) @(posedge clk);
        if (trc.busy) begin
            $display("FAIL flip: a pass started while the read-back is on");
            errors = errors + 1;
        end
        hold = 0;
        // a long capture waiting for a pass: stopped in the pass's last clock or early, it never begins and the record
        // stays; started again while waiting, it begins once
        capture(8'sd10, 16'd0, 16'd512);
        complete;
        pulse;
        wait_pass;
        for (k = 0; k < 3; k = k + 1) begin
            {b0, f0} = {begins, first};
            pulse;
            repeat (100) @(posedge clk);
            write(`R_ACQ_POST, 16'd1024);
            write(`R_ACQ_CMD, 16'd1);
            repeat (20) @(posedge clk);
            if (!acq.waiting) begin
                $display("FAIL flip: a long capture did not wait for the pass (%0d)", k);
                errors = errors + 1;
            end
            if (k != 2) begin                       // in the pass's last clock: a stop, or a start again
                for (i = 0; i < 100000 && !(trc.cols.we && trc.cols.wa == 9'd299 && trc.busy); i = i + 1)
                    @(posedge clk) #1;
                if (i == 100000) begin
                    $display("FAIL flip: the pass's last column never came");
                    errors = errors + 1;
                end
                {wr, wa, wd} = {1'b1, `R_ACQ_CMD, k == 0 ? 16'd2 : 16'd1};
                @(posedge clk) #1 wr = 0;
            end else write(`R_ACQ_CMD, 16'd2);
            wait_pass;
            repeat (20) @(posedge clk);
            ctrl(v);
            if (k != 1 && (begins != b0 || first != f0 || !r_ok || !v[6])) begin
                $display("FAIL flip: stopped while waiting (%0d): %0d begins, record %0s, bit 6 %b", k, begins - b0,
                         first != f0 || !r_ok ? "lost" : "kept", v[6]);
                errors = errors + 1;
            end
            if (k == 1 && begins != b0 + 1) begin
                $display("FAIL flip: started again while waiting: %0d begins (want 1)", begins - b0);
                errors = errors + 1;
            end
            if (k == 1) begin
                write(`R_ACQ_CMD, 16'd4);           // the signal is flat: force the trigger
                complete;
            end
        end
        // a record in half 1, then roll begun during its pass: roll waits for it, and bit 6 then reads 0
        capture(8'sd10, 16'd0, 16'd512);
        complete;
        capture(8'sd10, 16'd0, 16'd512);
        complete;
        pulse;
        wait_pass;
        ctrl(v);
        if (!r_split || !r_bank || !v[6]) begin
            $display("FAIL flip: the record before roll: split %b, half %b, bit 6 %b (want 1 1 1)", r_split, r_bank,
                     v[6]);
            errors = errors + 1;
        end
        {d0, n0} = {dones, waited};
        pulse;
        repeat (100) @(posedge clk);
        if (!trc.busy) begin
            $display("FAIL flip: the pass was over before roll began");
            errors = errors + 1;
        end
        s_a = -8'sd100;
        write(`R_ACQ_MODE, 16'h0040);
        write(`R_ACQ_CMD, 16'd1);
        wait_pass;
        repeat (4) @(posedge clk);
        ctrl(v);
        if (dones != d0 + 1 || waited != n0 + 1 || v[6]) begin
            $display("FAIL flip: roll begun during a pass: %0d shown (want 1), %0d waited (want 1), bit 6 %b (want 0)",
                     dones - d0, waited - n0, v[6]);
            errors = errors + 1;
        end
        check("the pass roll waited for", 8'd109);
        $display("%0d words read as they were written, %0d words wrong", m_hits, m_wrong);
        if (m_wrong != 0) errors = errors + 1;
        if (errors == 0) $display("PASS flip");
        $finish;
    end
endmodule
