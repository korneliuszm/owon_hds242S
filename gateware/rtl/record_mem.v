// The record: 32K x 16 in all sixteen ERAM32K blocks, each with its own output register: choosing among sixteen in the
// clock of the read itself missed 125 MHz. rdata follows raddr by two clocks and still has that choice in it: register it.
// What a block gives for a word written in the same clock isn't known, so such a read gets the new word from beside it.
module record_mem #(parameter AW = 15) (
    input               clk,
    input               we,
    input      [AW-1:0] waddr,
    input      [15:0]   wdata,
    input      [AW-1:0] raddr,
    output     [15:0]   rdata
);
    localparam BW = AW - 4;
    wire [15:0] q [0:15];
    reg  [3:0]  bank1, bank2;
    reg         hit1, hit2;
    reg  [15:0] new1, new2;
    initial {bank1, bank2, hit1, hit2, new1, new2} = 42'd0;
    always @(posedge clk) begin
        bank1 <= raddr[AW-1:BW];
        bank2 <= bank1;
        {hit1, hit2} <= {we && waddr == raddr, hit1};
        {new1, new2} <= {wdata, new1};
    end
    assign rdata = hit2 ? new2 : q[bank2];
    wire [11:0] wb = {{(12 - BW){1'b0}}, waddr[BW-1:0]}, rb = {{(12 - BW){1'b0}}, raddr[BW-1:0]};   // benches: fewer
    wire        unused = &{1'b0, wb[11], rb[11]};
    genvar i;
    generate
        for (i = 0; i < 16; i = i + 1) begin : block
            record_block ram (.clk(clk), .we(we && waddr[AW-1:BW] == i), .waddr(wb[10:0]), .wdata(wdata),
                              .raddr(rb[10:0]), .rdata(q[i]));
        end
    endgenerate
endmodule
