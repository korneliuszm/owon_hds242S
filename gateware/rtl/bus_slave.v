// The MCU's asynchronous 16-bit bus (EXMC bank 0 region 0) into the 125 MHz domain.
// Writes: address and data travel through the same registers as the strobe, so the last sample taken with NWE low is
// used; the MCU holds data only 1 HCLK (8.3 ns) past NWE, too short to sample after a synchronised edge.
// Reads: the address is followed all the time, so the answer is under way before NOE falls. rd_data must follow
// rd_addr by RD_LATENCY clocks. The answer is frozen RD_LATENCY + 1 clocks after the strobe is seen (LONG's one clock
// later): the MCU never samples a changing one.
module bus_slave #(parameter RD_LATENCY = 1, parameter [7:0] LONG = 8'hFF) (
    input             clk,
    input             rst,
    input      [7:0]  pin_a,
    input      [15:0] pin_d,
    input             pin_ne,
    input             pin_noe,
    input             pin_nwe,
    (* iob = "true" *)
    output reg [15:0] pin_q,
    output            pin_oe,
    output reg        wr,
    output reg [7:0]  wr_addr,
    output reg [15:0] wr_data,
    output reg [7:0]  rd_addr,
    input      [15:0] rd_data,
    output reg        rd_end,   // one pulse after each read, rd_addr still valid: data ports move on
    output            rd_busy   // a read's strobe is in sight: rd_addr is the read's own until rd_end
);
    // Only ever driven while the MCU itself asserts chip select and read strobe
    assign pin_oe = !pin_ne && !pin_noe;

    generate
        if (RD_LATENCY < 1 || RD_LATENCY > 4) begin : refuse
            RD_LATENCY_must_be_1_to_4 stop();       // age saturates at 7: the answer would never freeze
        end
    endgenerate

    // First samples in the pads themselves, so all lines arrive alike
    (* iob = "true" *) reg [7:0]  a1;
    (* iob = "true" *) reg [15:0] d1;
    (* iob = "true" *) reg        ne1, noe1, nwe1;
    reg [7:0]  a2, a3;
    reg [15:0] d2, d3;
    reg [3:1]  w, r;
    reg [2:0]  age;
    reg        long_;           // rd_addr is LONG: it stands from age 1 on, and only age 2 and later ask
    assign rd_busy = r[3];

    always @(posedge clk) begin
        a1 <= pin_a;
        a2 <= a1;
        a3 <= a2;
        d1 <= pin_d;
        d2 <= d1;
        d3 <= d2;
        ne1  <= pin_ne;
        noe1 <= pin_noe;
        nwe1 <= pin_nwe;
        w  <= {w[2:1], !ne1 && !nwe1};
        r  <= {r[2:1], !ne1 && !noe1};
        wr <= w[3] && w[2] && !w[1];
        rd_end <= r[3] && r[2] && !r[1];
        if (w[2] && !w[1]) begin
            wr_addr <= a3;
            wr_data <= d3;
        end
        if (r[1] && !r[2]) begin
            age <= 3'd0;
        end else if (r[1] && age != 3'd7) begin
            age <= age + 3'd1;
        end
        // After a read the address stays for rd_end. Straight after another read it is taken with the strobe.
        if (r[3:1] == 3'd0 || (r[2:1] == 2'b11 && age == 3'd0)) rd_addr <= a2;
        long_ <= rd_addr == LONG;
        // LONG, a data port whose word stands still in a read, one clock more: its first after RD_POS makes it in time
        if (!r[1] || !r[2] || age <= RD_LATENCY[2:0] + (long_ ? 3'd2 : 3'd1)) pin_q <= rd_data;
        if (rst) begin
            w <= 3'd0;
            r <= 3'd0;
            wr <= 1'b0;
            rd_end <= 1'b0;
            age <= 3'd7;
        end
    end
endmodule
