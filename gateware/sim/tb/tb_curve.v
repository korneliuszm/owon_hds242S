// The sin(x)/x curve over averages (ACQ_MODE bit 9): acquire with its walk, the read port and the traces together. The
// signal repeats exactly, so every average is the same and each step of it writes the values that are there: the picture of
// a pass under way beside the walk is the one drawn after the stop. The passes hold up neither captures nor walks.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_curve;
    localparam AW = 10;
    reg clk = 0, rst = 1;
    always #4 clk = !clk;
    reg                wr = 0, frame = 0, a_req = 0;
    reg       [7:0]    wa = 0, ra = `R_AVG_COUNT;
    reg       [15:0]   wd = 0;
    reg signed [7:0]   s_a = 0, s_b = 0;
    reg       [AW-1:0] a_addr = 0;
    wire               we, r_ok, r_one, r_hires, r_src, r_peak, r_new, r_wrap, r_placed, r_more, w_begin, p_busy;
    wire               t_req, t_gnt, t_val, v_req, v_gnt, v_val, a_gnt;
    wire signed [10:0] r_place;
    wire      [AW:0]   r_len;
    wire      [AW-1:0] waddr, first, raddr, t_addr, v_addr, r_mask, r_base, w_mask, w_base, p_mask, p_base;
    wire      [15:0]   wdata, rdata, rd_acq, rd_trc;
    acquire #(.AW(AW)) acq (.clk(clk), .gen_cycle(1'b0),
                            .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(1'b0), .rd_busy(1'b0),
                            .p_busy(p_busy), .p_mask(p_mask), .p_base(p_base), .rd(rd_acq), .s_a(s_a), .s_b(s_b),
                            .we(we), .waddr(waddr), .wdata(wdata), .first(first), .rec_ok(r_ok), .rec_mask(r_mask),
                            .rec_base(r_base), .rec_one(r_one), .rec_hires(r_hires), .rec_src(r_src), .rec_peak(r_peak),
                            .rec_len(r_len), .rec_new(r_new), .rec_wrap(r_wrap), .w_begin(w_begin), .w_mask(w_mask),
                            .w_base(w_base), .rec_place(r_place), .rec_placed(r_placed), .more_to_come(r_more),
                            .v_req(v_req), .v_addr(v_addr), .v_gnt(v_gnt), .v_val(v_val), .rdata(rdata));
    record_mem #(.AW(AW)) mem (.clk(clk), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr), .rdata(rdata));
    record_port #(.AW(AW)) port_r (.clk(clk), .a_req(a_req), .a_addr(a_addr), .a_gnt(a_gnt), .a_mask(r_mask), .a_base(r_base),
                                   .b_req(t_req), .b_addr(t_addr), .b_gnt(t_gnt), .b_val(t_val), .b_mask(p_mask),
                                   .b_base(p_base), .c_req(v_req), .c_addr(v_addr), .c_gnt(v_gnt), .c_val(v_val),
                                   .raddr(raddr));
    traces #(.AW(AW)) trc (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(1'b0), .rd(rd_trc),
                           .frame(frame), .x(9'd0), .y(8'd0), .on(1'b1), .sx(9'd0), .sy(8'd0), .hold(1'b0),
                           .c_ch1(16'd1), .c_ch2(16'd2), .c_dot(16'd4), .c_edge(16'd3), .c_ref(16'd5), .first(first),
                           .shown(r_ok), .r_mask(r_mask), .r_base(r_base), .rec_new(r_new), .rec_place(r_place),
                           .rec_placed(r_placed), .more(r_more), .w_begin(w_begin), .w_mask(w_mask), .w_base(w_base),
                           .p_busy(p_busy), .p_mask(p_mask), .p_base(p_base), .len(r_len), .wrap(r_wrap), .one(r_one),
                           .hires(r_hires), .peak(r_peak), .src(r_src), .req(t_req), .addr(t_addr), .gnt(t_gnt),
                           .val(t_val), .rdata(rdata));
    wire integer lost, curves, longest;
    curve_watch cw (.clk(clk), .busy(trc.busy), .curve(trc.cols.f_sinc), .done(trc.done), .v(trc.cols.s_v),
                    .hv(trc.cols.hv), .hpop(trc.cols.hpop), .lost(lost), .passes(curves), .longest(longest));

    integer errors = 0, seed = 9, r, i, k, n, t = 0, period = 60, two, walks = 0, during = 0, compared = 0, shapes = 0;
    task bad(input [8*60:1] what);
        begin
            errors = errors + 1;
            if (errors < 12) $display("FAIL curve: %0s, run %0d (%0t)", what, r, $time);
        end
    endtask
    // sines, each capture's the same: the trigger finds the same sample of it every time
    always @(posedge clk) begin
        #1;
        t = (t + 1) % period;
        s_a = $rtoi(90.0 * $sin(6.2831853 * (t + 0.3) / period));
        s_b = r % 3 == 2 ? $rtoi(90.0 * $sin(6.2831853 * (t + 0.8) / period)) :     // interleaved: 4 ns later
              $rtoi(60.0 * $sin(6.2831853 * (t + 7.0) / period) + 30.0 * $sin(6.2831853 * 5 * t / period));
        a_req = $unsigned($random(seed)) % 8 == 0;           // the MCU reads the record beside it
        a_addr = $random(seed);
        if (acq.v_done) begin
            walks = walks + 1;
            if (trc.busy) during = during + 1;
        end
    end
    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #2 {wr, wa, wd} = {1'b1, a, d};
            @(posedge clk) #2 wr = 0;
        end
    endtask
    // a frame, until its pass is shown
    task pass;
        begin
            @(posedge clk) #2 frame = 1;
            @(posedge clk) #2 frame = 0;
            for (i = 0; i < 20000 && !trc.swap; i = i + 1) @(posedge clk);
            if (!trc.swap) bad("no pass shown");
            repeat (3) @(posedge clk);
        end
    endtask
    reg [31:0] rows [0:299], got;
    task columns(input integer keep);                       // what the shown bank holds: kept, or compared with that
        for (k = 0; k < 300; k = k + 1) begin
            got = trc.layer.front ? {trc.layer.a1[k], trc.layer.b1[k]} : {trc.layer.a0[k], trc.layer.b0[k]};
            if (keep) begin
                if (k > 2 && got !== rows[k - 1]) shapes = shapes + 1;
                rows[k] = got;
            end else begin
                compared = compared + 1;
                if (got !== rows[k]) begin
                    bad("a column drawn beside the walk");
                    k = 300;
                end
            end
        end
    endtask
    initial begin
        #100000000 $display("FAIL curve: still running, run %0d", r);
        $finish;
    end
    initial begin
        repeat (4) @(posedge clk);
        #2 rst = 0;
        write(`R_TRG_HYST, 16'd6);
        write(`R_AVG_SHIFT, 16'd3);
        write(`R_ACQ_DIV0, 16'd1);
        write(`R_ACQ_WAIT0, 16'd2000);
        // the whole memory written once: the first average takes the old word away again, which an x doesn't survive
        write(`R_ACQ_MODE, 16'h0011);
        write(`R_ACQ_POST, 16'd1024);
        write(`R_ACQ_CMD, 16'd1);
        while (!acq.ready) @(posedge clk);
        for (r = 0; r < 24; r = r + 1) begin
            two = r % 3 == 0;                               // two channels, one, interleaved
            period = 6 + $unsigned($random(seed)) % 60;     // down to 6 samples a cycle, 3 of CH2's fifth past Nyquist
            write(`R_ACQ_MODE, 16'h0200 | r % 3);
            write(`R_ACQ_PRE, 16'd128);
            write(`R_ACQ_POST, 16'd384);
            write(`R_TRACE_START0, $unsigned($random(seed)) % 8192);
            write(`R_TRACE_STEP, 16'd6 + $unsigned($random(seed)) % 200);
            write(`R_TRACE_INTERP, r % 8 != 7);
            write(`R_TRACE_CTRL, 16'h0003);
            write(`R_ACQ_CMD, 16'd1);
            walks = 0;
            while (walks < 10) @(posedge clk);          // settled at 8 captures, of this run
            walks = 0;
            pass;
            columns(1);
            for (n = 0; n < 4; n = n + 1) begin
                pass;
                columns(0);
            end
            if (r % 8 != 7 && walks < 5) bad("the walks stand still beside the passes");
            write(`R_ACQ_CMD, 16'd2);
            repeat (3000) @(posedge clk);
            if (acq.walking) bad("a walk goes on after the stop");
            pass;                                           // the record at rest
            columns(0);
        end
        $display("%0d walks ended beside a pass; %0d columns compared, %0d unlike their neighbour; %0d passes with the curve, %0d clocks the longest",
                 during, compared, shapes, curves, longest);
        if (during < 100 || compared < 30000 || shapes < 2000) bad("too little seen");
        if (lost != 0 || curves < 100 || longest >= 16384) bad("the curve's values lost, or its passes too long");
        if (errors == 0) $display("PASS curve (%0d columns compared)", compared);
        $finish;
    end
endmodule
