// The traces against trace_model.py, through TRACE_*: a record, a view, a pass while readout's side is busy or not,
// frames and other views written meanwhile; then every pixel. Some passes end unshown, their record gone mid-way.
// After the first shown pass and at the end: the measurements and the 600 screen points, for run.py to compare.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_trace;
    localparam AW = 10;
    reg               clk = 0, rst = 1;
    always #4 clk = !clk;
    reg               we, wr, frame, one, hires, peak, src, shown, busy_on, rewrite, rd_end, wrap;
    reg      [AW-1:0] waddr, first;
    reg      [AW:0]   len;
    reg      [15:0]   wdata, wd;
    reg      [7:0]    wa, ra;
    reg      [8:0]    x;
    reg      [7:0]    y;
    reg      [8:0]    sx = 0;                 // the screen read-back's walk, sharing the column store's read port
    reg      [7:0]    sy = 0;
    reg      [15:0]   pan [0:76799], sb [0:76799];
    wire     [AW-1:0] raddr, t_addr;
    wire     [15:0]   rdata, rd, below, s_below, rd_m, m_al, m_ah, m_bl, m_bh;
    wire              m_go, m_take, m_ea, m_eb, m_over, m_join, m_done;
    wire              t_req, t_gnt, t_val, o_gnt, o_val;
    reg  [8:0] unit = 9'd256;                 // the record's, right only in the clock a pass begins
    reg [31:0] junk = 0;
    always @(posedge clk) junk <= $random;
    reg               o_req;
    reg      [AW-1:0] o_addr;
    wire     [AW-1:0] p_mask, p_base;
    record_mem #(.AW(AW)) mem (.clk(clk), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr), .rdata(rdata));
    record_port #(.AW(AW)) port_r (.clk(clk), .c_req(1'b0), .c_addr({AW{1'b0}}),
                                   .a_req(o_req), .a_addr(o_addr), .a_gnt(o_gnt), .a_val(o_val),
                                   .b_req(t_req), .b_addr(t_addr), .b_gnt(t_gnt), .b_val(t_val), .a_mask({AW{1'b1}}),
                                   .a_base({AW{1'b0}}), .b_mask(p_mask), .b_base(p_base), .raddr(raddr));
    traces #(.AW(AW)) trc (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd(rd),
                           .frame(frame), .x(x),
                           .y(y), .on(1'b1), .sx(sx), .sy(sy), .s_below(s_below), .hold(1'b0), .c_ch1(16'd1),
                           .c_ch2(16'd2), .c_dot(16'd4), .c_edge(16'd3), .c_ref(16'd5),
                           .first(first), .shown(shown), .r_mask({AW{1'b1}}), .r_base({AW{1'b0}}), .rec_new(1'b0), .rec_place(11'sd0), .rec_placed(1'b1), .more(1'b1), .w_begin(1'b0),
                           .w_mask({AW{1'b1}}), .w_base({AW{1'b0}}), .p_mask(p_mask), .p_base(p_base), .len(len), .wrap(wrap),
                           .one(one), .hires(hires), .peak(peak), .src(src),
                           .req(t_req), .addr(t_addr), .gnt(t_gnt), .val(t_val), .rdata(rdata), .below(below),
                           .m_go(m_go), .m_take(m_take), .m_ea(m_ea), .m_eb(m_eb), .m_al(m_al), .m_ah(m_ah),
                           .m_bl(m_bl), .m_bh(m_bh), .m_over(m_over), .m_join(m_join), .m_done(m_done));
    meas mz (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd(rd_m), .go(m_go),
             .unit(m_go ? unit : junk[8:0]), .take(m_take), .ea(m_ea), .eb(m_eb), .al(m_al), .ah(m_ah), .bl(m_bl), .bh(m_bh),
             .over(m_over), .with_prev(m_join), .done(m_done),
             .hyst(8'd12), .s_a(8'sd0), .s_b(8'sd0));
    wire integer lost, curves, longest;       // the curve's values, its passes
    curve_watch cw (.clk(clk), .busy(trc.busy), .curve(trc.cols.f_sinc), .done(trc.done), .v(trc.cols.s_v),
                    .hv(trc.cols.hv), .hpop(trc.cols.hpop), .lost(lost), .passes(curves), .longest(longest));
    integer dones = 0;                        // shown passes in this case
    always @(posedge clk) if (trc.done) dones <= dones + 1;
    // readout's side, asking at random when busy_on: the drawer waits
    always @(posedge clk) begin
        o_req  <= busy_on && ($random & 3) != 0;
        o_addr <= $random;
    end
    integer fi, fo, fm, n, i, k, k2, xi, yi, w, waited, errors, ch, m;
    integer v [0:19];
    reg [31:0] r32;
    reg [15:0] c, sq0, sq1;
    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #1 {wr, wa, wd} = {1'b1, a, d};
            @(posedge clk) #1 wr = 0;
        end
    endtask
    task read(input [7:0] a, output [15:0] q);
        begin
            @(posedge clk) #1 ra = a;
            @(posedge clk) #1 q = rd | rd_m;
        end
    endtask
    // a data port: its word 3 clocks after its index moved, then rd_end moves it on
    task rport(input [7:0] a, output [15:0] q);
        begin
            @(posedge clk) #1 ra = a;
            repeat (3) @(posedge clk);
            #1 q = rd | rd_m;
            rd_end = 1;
            @(posedge clk) #1 rd_end = 0;
        end
    endtask
    // the measurements as "<tag> <shown passes> <MEAS_SEQ> <CH1's 27 words> <CH2's 27>", MEAS_SEQ the same after
    task read_set(input [7:0] tag);
        begin
            read(`R_MEAS_SEQ, sq0);
            $fwrite(fm, "%c %0d %h", tag, dones, sq0);
            for (ch = 0; ch < 2; ch = ch + 1) begin
                write(`R_MEAS_IDX, ch * 32);
                for (m = 0; m < 27; m = m + 1) begin
                    rport(`R_MEAS_DATA, c);
                    $fwrite(fm, " %h", c);
                end
                read(`R_MEAS_IDX, c);
                if (c !== ch * 32 + 27) begin
                    $display("FAIL trace: MEAS_IDX %h after 27 reads, case %0d", c, n);
                    errors = errors + 1;
                end
            end
            read(`R_MEAS_SEQ, sq1);
            if (sq1 !== sq0) begin
                $display("FAIL trace: MEAS_SEQ moved during a read with no pass, case %0d", n);
                errors = errors + 1;
            end
            $fwrite(fm, "\n");
        end
    endtask
    task pulse;
        begin
            @(posedge clk) #1 frame = 1;
            @(posedge clk) #1 frame = 0;
        end
    endtask
    reg [8*400:1] name;
    reg [320*8:1] line;
    initial begin
        {we, wr, frame, one, hires, peak, src, shown, busy_on, o_req, rd_end, wrap} = 12'd0;
        {waddr, first, len, wdata, wd, wa, ra, x, y} = 0;
        errors = 0;
        if (!$value$plusargs("cases=%s", name)) $finish;
        fi = $fopen(name, "r");
        if (!$value$plusargs("out=%s", name)) $finish;
        fo = $fopen(name, "w");
        if (!$value$plusargs("meas=%s", name)) $finish;
        fm = $fopen(name, "w");
        repeat (4) @(posedge clk);
        #1 rst = 0;
        n = 0;
        // format, the record's place and length, START, STEP and its fine bits, gains, positions, what is shown, ...,
        // roll's ring written through, a count in the record's points, the curve
        while ($fscanf(fi, "%d %d %d %d %h %h %h %h %h %h %h %h %h %d %d %d %d %d %d %d", v[0], v[1], v[2], v[3], v[4], v[5],
                       v[6], v[7], v[16], v[8], v[9], v[10], v[11], v[12], v[13], v[14], v[15], v[17], v[18],
                       v[19]) == 20)
        begin
            for (k = 0; k < (1 << AW); k = k + 1) begin
                i = $fscanf(fi, "%h", w);
                @(posedge clk) #1 {we, waddr, wdata} = {1'b1, k[AW-1:0], w[15:0]};
            end
            @(posedge clk) #1 we = 0;
            dones = 0;
            one = v[0] != 0;
            hires = v[1] != 0;
            peak = v[2] != 0;
            src = v[3] != 0;
            first = v[4];
            len = v[5];
            wrap = v[17] != 0;
            unit = v[18];
            busy_on = v[14] != 0;
            shown = 1;
            r32 = v[6];
            write(`R_TRACE_START0, r32[15:0]);
            write(`R_TRACE_START1, r32[31:16]);
            write(`R_TRACE_STEP, v[7]);
            write(`R_TRACE_STEP_FINE, v[16]);
            write(`R_TRACE_INTERP, v[19]);
            write(`R_TRACE_GAIN_A, v[8]);
            write(`R_TRACE_GAIN_B, v[9]);
            write(`R_TRACE_POS_A, v[10]);
            write(`R_TRACE_POS_B, v[11]);
            write(`R_TRACE_CTRL, (v[13] != 0 ? 16'd4 : 16'd0) | v[12] | 16'd8);    // held: a frame starts no pass
            pulse;
            repeat (4) @(posedge clk);
            if (trc.busy) begin
                $display("FAIL trace: a pass began while held, case %0d", n);
                errors = errors + 1;
            end
            write(`R_TRACE_CTRL, (v[13] != 0 ? 16'd4 : 16'd0) | v[12]);
            read(`R_TRACE_STEP, c);
            r32 = v[7];
            if (c !== r32[15:0]) begin
                $display("FAIL trace: TRACE_STEP reads %h, not %h", c, r32[15:0]);
                errors = errors + 1;
            end
            read(`R_TRACE_STEP_FINE, c);
            r32 = v[16];
            if (c !== {8'd0, r32[7:0]}) begin
                $display("FAIL trace: TRACE_STEP_FINE reads %h, not %h", c, r32[7:0]);
                errors = errors + 1;
            end
            read(`R_TRACE_INTERP, c);
            if (c !== v[19]) begin
                $display("FAIL trace: TRACE_INTERP reads %h, not %0d", c, v[19]);
                errors = errors + 1;
            end
            read(`R_TRACE_CTRL, c);
            if (c[6] !== 1'b0 || c[5] !== 1'b1) begin
                $display("FAIL trace: TRACE_CTRL %h after a write, case %0d", c, n);
                errors = errors + 1;
            end
            pulse;
            // meanwhile: frames, and another view written but not applied
            rewrite = v[15] == 0 && n % 3 == 1;    // CTRL written again during the pass: bit 6 waits for the next
            for (k = 0; k < 6; k = k + 1) begin
                repeat ($urandom % 40) @(posedge clk);
                if (rewrite && k == 0) write(`R_TRACE_CTRL, (v[13] != 0 ? 16'd4 : 16'd0) | v[12]);
                pulse;
                r32 = $urandom;
                write(`R_TRACE_START0 + k, r32[15:0]);
                if (k == 1) write(`R_TRACE_STEP_FINE, r32[31:16]);
                if (k == 2) write(`R_TRACE_INTERP, v[19] == 0);
                if (v[15] != 0 && k == 2) shown = 0;     // the record goes: the pass ends unshown
            end
            waited = 0;
            c = 16'h0010;
            while (c[4] && waited < 100000) begin
                read(`R_TRACE_CTRL, c);
                waited = waited + 1;
            end
            if (c[4] || c[6] !== (v[15] == 0 && !rewrite)) begin
                $display("FAIL trace: TRACE_CTRL %h at the end, case %0d", c, n);
                errors = errors + 1;
            end
            read_set("F");
            // again: the view applied, not the one written since; a frame may find a word still on its way
            for (k = 0; k < 20 && (k == 0 || (shown && !trc.busy)); k = k + 1) begin
                pulse;
                repeat (2) @(posedge clk);
            end
            if (shown && !trc.busy) begin
                $display("FAIL trace: no second pass, case %0d", n);
                errors = errors + 1;
            end
            c = 16'h0010;
            while (c[4] && waited < 200000) begin
                read(`R_TRACE_CTRL, c);
                waited = waited + 1;
            end
            if (c[6] !== (v[15] == 0)) begin
                $display("FAIL trace: TRACE_CTRL %h after the second pass, case %0d", c, n);
                errors = errors + 1;
            end
            read_set("E");
            write(`R_POINTS_IDX, 16'd0);               // CH1's 300 columns, then CH2's
            $fwrite(fm, "P");
            for (m = 0; m < 600; m = m + 1) begin
                rport(`R_POINTS_DATA, c);
                $fwrite(fm, " %h", c);
            end
            $fwrite(fm, "\n");
            read(`R_POINTS_IDX, c);
            if (c !== 16'd0) begin
                $display("FAIL trace: POINTS_IDX %h after 600 reads, case %0d", c, n);
                errors = errors + 1;
            end
            fork
                for (yi = 0; yi < 240; yi = yi + 1) begin
                    for (xi = 0; xi < 320; xi = xi + 1) begin
                        {x, y} = {xi[8:0], yi[7:0]};
                        repeat (5) @(posedge clk);
                        #1 line[(320 - xi) * 8 -: 8] = "0" + below[7:0];
                        pan[yi * 320 + xi] = below;
                    end
                    $fwrite(fo, "%0s\n", line);
                end
                if (n < 3) for (k = 0; k < 76800; k = k + 1) begin
                    sx = k % 320;
                    sy = k / 320;
                    repeat (9) @(posedge clk);         // sampled as shot.v does; 11 a pixel varies the phase
                    #1 sb[k] = s_below;
                    repeat (2) @(posedge clk);
                    #1;
                end
            join
            if (n < 3) begin
                k2 = 0;
                for (k = 0; k < 76800; k = k + 1) if (sb[k] !== pan[k]) begin
                    if (k2 < 4) $display("FAIL trace: read-back px %0d %h, panel %h, case %0d", k, sb[k], pan[k], n);
                    k2 = k2 + 1;
                end
                errors = errors + k2;
            end
            n = n + 1;
        end
        $display("%0d passes with the curve, %0d clocks the longest", curves, longest);
        if (lost != 0 || curves == 0 || longest >= 16384) begin
            $display("FAIL trace: %0d values of the curve lost, or a pass longer than a capture", lost);
            errors = errors + 1;
        end
        if (errors == 0) $display("PASS trace (%0d pictures drawn)", n);
        $finish;
    end
endmodule
