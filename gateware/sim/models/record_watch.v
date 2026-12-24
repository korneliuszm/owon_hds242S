// For the benches: every word record_mem gives is the one last written to its address, a write in the read's own clock
// included, whoever reads and whatever writes. hits counts the reads asked for (asked: a grant) at the word being written.
module record_watch #(parameter AW = 10) (
    input            clk,
    input            asked,         // record_port gives this clock to a reader: raddr is its address a clock on
    input            we,
    input [AW-1:0]   waddr,
    input [15:0]     wdata,
    input [AW-1:0]   raddr,
    input [15:0]     rdata,
    output integer   wrong,
    output integer   hits
);
    reg [15:0] copy [0:(1 << AW) - 1];
    reg        known [0:(1 << AW) - 1];
    reg [15:0] want1, want2;
    reg        on1, on2, asked1;
    integer    i;
    initial begin
        for (i = 0; i < (1 << AW); i = i + 1) known[i] = 1'b0;
        {want1, want2, on1, on2, asked1} = 35'd0;
        wrong = 0;
        hits = 0;
    end
    wire same = we && waddr == raddr;
    always @(posedge clk) begin
        if (we) {copy[waddr], known[waddr]} <= {wdata, 1'b1};
        {want1, on1} <= same ? {wdata, 1'b1} : {copy[raddr], known[raddr]};
        {want2, on2} <= {want1, on1};
        asked1 <= asked;
        if (on2 && rdata !== want2) wrong <= wrong + 1;
        if (asked1 && same) hits <= hits + 1;
    end
endmodule
