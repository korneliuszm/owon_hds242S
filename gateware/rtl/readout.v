// The MCU's way into the record: RD_POS sets the place (0 is the record's oldest word), each RD_DATA read moves on by
// one; with bit 15 it is an address of the whole memory. Two words are kept fetched ahead, so back-to-back reads find theirs ready; words asked before an RD_POS are
// dropped.
`include "fh_regs.vh"
module readout #(parameter AW = 15) (
    input               clk,
    input               rst,
    input               wr,
    input      [7:0]    wa,
    input      [15:0]   wd,
    input      [7:0]    ra,
    input               rd_end,
    output reg [15:0]   rd,
    input      [AW-1:0] first,      // where the oldest word sits
    output reg          raw,        // the place is an address: no region's
    output reg          req,        // to record_port
    output reg [AW-1:0] addr,
    input               gnt,
    input               val,
    input      [15:0]   rdata
);
    reg [AW-1:0] pos, ask;
    reg [15:0]   e0, e1;            // the words at pos and pos + 1, as far as they are in
    reg [1:0]    cnt, fly;          // words in e0/e1; words asked under the current gen, not yet in
    reg [1:0]    gen, g1, g2, g3;   // RD_POS's count, carried with each word asked
    wire set = wr && wa == `R_RD_POS;
    reg  mine;                      // ra is RD_DATA: it stands for a clock and more before rd_end (bus_slave.v)
    wire move = rd_end && mine;
    wire pop = move && cnt != 2'd0;
    wire got = val && g3 == gen;    // only while cnt is 0 or 1, so e1 is free then
    wire issue = !set && {1'b0, cnt} + {1'b0, fly} < 3'd2 && (!req || gnt);   // a read's end refills a clock later
    initial begin
        {pos, ask, addr} = {(3 * AW){1'b0}};
        {e0, e1, rd} = 48'd0;
        {cnt, fly, gen, g1, g2, g3} = 12'd0;
        {req, raw, mine} = 3'b000;
    end
    always @(posedge clk) begin
        {g1, g2, g3} <= {gen, g1, g2};
        mine <= ra == `R_RD_DATA;
        if (got) e1 <= rdata;
        if (set) begin
            raw  <= wd[15];
            pos  <= wd[AW-1:0];
            ask  <= wd[AW-1:0] + 1'b1;
            addr <= wd[15] ? wd[AW-1:0] : first + wd[AW-1:0];
            req  <= 1'b1;
            gen  <= gen + 2'd1;
            cnt  <= 2'd0;
            fly  <= 2'd1;
        end else begin
            if (pop) pos <= pos + 1'b1;    // a read with nothing in moves nothing: RD_POS shows it
            if (pop) begin
                e0 <= cnt == 2'd2 ? e1 : rdata;
            end else if (got && cnt == 2'd0) begin
                e0 <= rdata;
            end
            cnt <= cnt + {1'b0, got} - {1'b0, pop};
            fly <= fly + {1'b0, issue} - {1'b0, got};
            if (issue) begin
                req  <= 1'b1;
                addr <= raw ? ask : first + ask;
                ask  <= ask + 1'b1;
            end else if (gnt) req <= 1'b0;
        end
        rd <= ra == `R_RD_DATA ? e0 : ra == `R_RD_POS ? {raw, {(15-AW){1'b0}}, pos} : 16'd0;
        if (rst) begin
            {cnt, fly} <= 4'd0;
            {req, raw} <= 2'b00;
            {pos, ask} <= {(2 * AW){1'b0}};
            gen <= gen + 2'd1;          // words asked before the reset are dropped
        end
    end
endmodule
