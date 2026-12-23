// A start written in each clock from 8 before to 7 after the end of a repeated capture, where the next one starts by itself: a refused one
// leaves the capture idle, one with good settings runs with those
`timescale 1ns/1ps
`include "fh_regs.vh"
module tb_restart;
    localparam AW = 10;
    reg clk = 0, rst = 1;
    always #4 clk = !clk;
    reg               wr = 0;
    reg        [7:0]  wa = 0;
    reg        [15:0] wd = 0;
    wire signed [7:0] s_a = 8'sd5, s_b = 8'sd5;     // no trigger but auto's: every capture takes as long
    wire              we, r_new;
    wire       [AW-1:0] waddr;
    wire       [15:0] wdata, status;
    wire       [AW:0] r_len;
    acquire #(.AW(AW)) acq (.clk(clk), .gen_cycle(1'b0), .v_gnt(1'b0), .v_val(1'b0), .rdata(16'd0),
                            .rst(rst), .wr(wr), .wa(wa), .wd(wd), .ra(`R_ACQ_STATUS), .rd_end(1'b0),
                            .rd_busy(1'b0), .p_busy(1'b0), .p_mask({AW{1'b1}}), .p_base({AW{1'b0}}), .rd(status), .s_a(s_a),
                            .s_b(s_b), .we(we), .waddr(waddr), .wdata(wdata), .rec_len(r_len), .rec_new(r_new));
    integer j, good, wrote = 0, news = 0, errors = 0, per, per2;
    wire    ends = acq.ready && !acq.ready_d;
    always @(posedge clk) begin
        if (we) wrote = wrote + 1;
        if (r_new) news = news + 1;
    end
    task write(input [7:0] a, input [15:0] d);
        begin
            @(posedge clk) #1 {wr, wa, wd} = {1'b1, a, d};
            @(posedge clk) #1 wr = 0;
        end
    endtask
    task period(output integer n);      // from this end to the next
        begin
            n = 1;
            @(negedge clk);
            while (!ends) begin
                n = n + 1;
                @(negedge clk);
            end
        end
    endtask
    initial begin
        repeat (4) @(posedge clk);
        #1 rst = 0;
        for (good = 0; good < 2; good = good + 1)
            for (j = -8; j < 8; j = j + 1) begin
                write(`R_ACQ_MODE, 16'h0090);       // repeat, auto
                write(`R_ACQ_DIV0, 16'd1);
                write(`R_ACQ_PRE, 16'd10);
                write(`R_ACQ_POST, 16'd20);
                write(`R_ACQ_WAIT0, 16'd0);         // auto's trigger at once
                write(`R_ACQ_WAIT1, 16'd0);
                write(`R_ACQ_CMD, 16'd1);
                repeat (300) @(posedge clk);
                if (good != 0) write(`R_ACQ_POST, 16'd40);
                else write(`R_ACQ_DIV0, 16'd0);     // refused
                period(per);
                period(per);
                period(per2);
                if (per != per2 || per < 20) begin
                    $display("FAIL restart: captures of %0d and %0d clocks", per, per2);
                    errors = errors + 1;
                end
                repeat (j < 0 ? per + j : j) @(posedge clk);
                #1 {wr, wa, wd} = {1'b1, `R_ACQ_CMD, 16'd1};
                @(posedge clk) #1 wr = 0;
                repeat (6) @(posedge clk);
                {wrote, news} = 64'd0;
                repeat (400) @(posedge clk);
                if (good != 0 ? news < 2 || r_len != 50 || status[5] : wrote != 0 || news != 0 || !status[5]
                    || acq.state != acq.IDLE) begin
                    $display("FAIL restart: %0s start %0d clocks from an end: state %0d, refused %0d, %0d words, %0d records",
                             good != 0 ? "a good" : "a refused", j, acq.state, status[5], wrote, news);
                    errors = errors + 1;
                end
                write(`R_ACQ_CMD, 16'd2);
                repeat (20) @(posedge clk);
            end
        if (errors == 0) $display("PASS restart");
        $finish;
    end
endmodule
