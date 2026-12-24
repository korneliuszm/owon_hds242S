// The two reference slots against ref_model.py, through REF_*: over the live traces of one record, each case's words
// written from its REF_IDX, REF_SHOW, then every pixel (the first case's read-back too). REF_IDX and REF_SHOW read
// back, REF_DATA reads 0 and its reads move nothing.
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_ref;
    localparam AW = 10;
    reg               clk = 0, rst = 1;
    always #4 clk = !clk;
    reg               we, wr, frame, rd_end;
    reg      [AW-1:0] waddr;
    reg      [15:0]   wdata, wd;
    reg      [7:0]    wa, ra;
    reg      [8:0]    x, sx;
    reg      [7:0]    y, sy;
    reg      [15:0]   pan [0:76799], sb [0:76799];
    wire     [AW-1:0] raddr, t_addr;
    wire     [15:0]   rdata, rd, below, s_below;
    wire              t_req, t_gnt, t_val, o_gnt, o_val;
    wire     [AW-1:0] p_mask, p_base;
    record_mem #(.AW(AW)) mem (.clk(clk), .we(we), .waddr(waddr), .wdata(wdata), .raddr(raddr), .rdata(rdata));
    record_port #(.AW(AW)) port_r (.clk(clk), .c_req(1'b0), .c_addr({AW{1'b0}}),
                                   .a_req(1'b0), .a_addr({AW{1'b0}}), .a_gnt(o_gnt), .a_val(o_val),
                                   .b_req(t_req), .b_addr(t_addr), .b_gnt(t_gnt), .b_val(t_val), .a_mask({AW{1'b1}}),
                                   .a_base({AW{1'b0}}), .b_mask(p_mask), .b_base(p_base), .raddr(raddr));
    traces #(.AW(AW)) trc (.clk(clk), .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(ra), .rd_end(rd_end), .rd(rd),
                           .frame(frame), .x(x), .y(y), .on(1'b1), .sx(sx), .sy(sy), .s_below(s_below), .hold(1'b0),
                           .c_ch1(16'd1), .c_ch2(16'd2), .c_dot(16'd4), .c_edge(16'd3), .c_ref(16'd5),
                           .first({AW{1'b0}}), .shown(1'b1), .r_mask({AW{1'b1}}), .r_base({AW{1'b0}}), .rec_new(1'b0), .rec_place(11'sd0), .rec_placed(1'b1), .more(1'b1),
                           .w_begin(1'b0), .w_mask({AW{1'b1}}), .w_base({AW{1'b0}}), .p_mask(p_mask), .p_base(p_base),
                           .len(11'd1024), .wrap(1'b0), .one(1'b0), .hires(1'b0), .peak(1'b0), .src(1'b0),
                           .req(t_req), .addr(t_addr), .gnt(t_gnt), .val(t_val), .rdata(rdata), .below(below));
    integer fi, fo, n, i, k, k2, xi, yi, w, errors, words;
    integer v [0:5];
    reg [15:0] c;
    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #1 {wr, wa, wd} = {1'b1, a, d};
            @(posedge clk) #1 wr = 0;
        end
    endtask
    // a read as the bus makes it: the answer 3 clocks after the index, then rd_end
    task read(input [7:0] a, output [15:0] q);
        begin
            @(posedge clk) #1 ra = a;
            repeat (3) @(posedge clk);
            #1 q = rd;
            rd_end = 1;
            @(posedge clk) #1 rd_end = 0;
        end
    endtask
    task check_reg(input [7:0] a, input [15:0] want);
        begin
            read(a, c);
            if (c !== want) begin
                $display("FAIL ref: register %h reads %h, not %h, case %0d", a, c, want, n);
                errors = errors + 1;
            end
        end
    endtask
    reg [8*400:1] name;
    reg [320*8:1] line;
    initial begin
        {we, wr, frame, rd_end} = 4'd0;
        {waddr, wdata, wd, wa, ra, x, y, sx, sy} = 0;
        errors = 0;
        if (!$value$plusargs("cases=%s", name)) $finish;
        fi = $fopen(name, "r");
        if (!$value$plusargs("out=%s", name)) $finish;
        fo = $fopen(name, "w");
        repeat (4) @(posedge clk);
        #1 rst = 0;
        check_reg(`R_REF_SHOW, 16'd0);                 // reset: nothing shown, from slot 0's column 0
        check_reg(`R_REF_IDX, 16'd0);
        // the record and its view, drawn once: a point a column from START, both channels at one row a count
        i = $fscanf(fi, "%h", w);
        write(`R_TRACE_START0, w[15:0]);
        for (k = 0; k < (1 << AW); k = k + 1) begin
            i = $fscanf(fi, "%h", w);
            @(posedge clk) #1 {we, waddr, wdata} = {1'b1, k[AW-1:0], w[15:0]};
        end
        @(posedge clk) #1 we = 0;
        write(`R_TRACE_STEP, 16'h0100);
        write(`R_TRACE_CTRL, 16'd7);
        @(posedge clk) #1 frame = 1;
        @(posedge clk) #1 frame = 0;
        repeat (4) @(posedge clk);
        while (trc.busy) @(posedge clk);
        repeat (4) @(posedge clk);
        n = 0;
        // traces shown, graticule, slots shown, the first REF_IDX, words, REF_IDX after them; the words
        while ($fscanf(fi, "%d %d %d %h %d %h", v[0], v[1], v[2], v[3], v[4], v[5]) == 6) begin
            write(`R_TRACE_CTRL, v[0] | (v[1] != 0 ? 16'd4 : 16'd0) | 16'd8);    // held: no new pass
            write(`R_REF_IDX, v[3]);
            check_reg(`R_REF_IDX, v[3]);
            words = v[4];
            for (k = 0; k < words; k = k + 1) begin
                i = $fscanf(fi, "%h", w);
                write(`R_REF_DATA, w[15:0]);
                if (k == 7) check_reg(`R_REF_DATA, 16'd0);    // reads 0, and move nothing
            end
            check_reg(`R_REF_IDX, v[5]);
            write(`R_REF_SHOW, v[2] | 16'hFFFC);
            check_reg(`R_REF_SHOW, v[2]);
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
                if (n == 0) for (k = 0; k < 76800; k = k + 1) begin
                    sx = k % 320;
                    sy = k / 320;
                    repeat (9) @(posedge clk);         // sampled as shot.v does
                    #1 sb[k] = s_below;
                    repeat (2) @(posedge clk);
                    #1;
                end
            join
            if (n == 0) begin
                k2 = 0;
                for (k = 0; k < 76800; k = k + 1) if (sb[k] !== pan[k]) begin
                    if (k2 < 4) $display("FAIL ref: read-back px %0d %h, panel %h", k, sb[k], pan[k]);
                    k2 = k2 + 1;
                end
                errors = errors + k2;
            end
            n = n + 1;
        end
        if (errors == 0) $display("PASS ref (%0d pictures drawn)", n);
        $finish;
    end
endmodule
