// The record's one read port: readout first, never held (its word after RD_POS is needed 4 clocks on), the traces
// take the clocks left; a word comes 3 clocks after its grant. Each side's addresses wrap inside its record's region.
module record_port #(parameter AW = 15) (
    input               clk,
    input               a_req,          // readout
    input      [AW-1:0] a_addr,
    output              a_gnt,
    output              a_val,
    input               b_req,          // the drawer: waits while readout asks
    input      [AW-1:0] b_addr,
    output              b_gnt,
    output              b_val,
    input      [AW-1:0] a_mask,         // readout's region: the shown record's, or all
    input      [AW-1:0] a_base,
    input      [AW-1:0] b_mask,         // the drawer's: the record's it took at go
    input      [AW-1:0] b_base,
    input               c_req,          // the averages' walk: what both leave, anywhere in the memory
    input      [AW-1:0] c_addr,
    output              c_gnt,
    output              c_val,
    output reg [AW-1:0] raddr
);
    reg [2:0] va, vb, vc;
    assign a_gnt = a_req;
    assign b_gnt = b_req && !a_req;
    assign a_val = va[2];
    assign b_val = vb[2];
    assign c_gnt = c_req && !a_req && !b_req;
    assign c_val = vc[2];
    initial {raddr, va, vb, vc} = {{AW{1'b0}}, 9'd0};
    always @(posedge clk) begin
        raddr <= a_req ? a_base | (a_addr & a_mask) : b_req ? b_base | (b_addr & b_mask) : c_addr;
        va <= {va[1:0], a_gnt};
        vb <= {vb[1:0], b_gnt};
        vc <= {vc[1:0], c_gnt};
    end
endmodule
