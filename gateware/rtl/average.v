// Averaging: after each capture a walk brings the running averages a step towards it. docs/gateware-design.md: formats.
// Two 8-bit samples a word in the record's upper half; one average a word, 8.8 bits, in its lower.
module average #(parameter AW = 15) (
    input                clk,
    input                rst,
    input                restart,       // a new start: what is in is dropped, a walk under way too
    input                go,            // a capture is complete and nothing writes: one clock, the rest in step with it
    input                real_trg,      // by a trigger; else it replaces the average, and the next one too
    input                two,           // two channels a word, else one channel's two samples
    input          [2:0] log2n,         // N, 1 to 5
    input     [AW-2:0]   first,         // the capture's oldest word in its half, MARGIN points before the record's first
    input signed   [3:0] place,         // its trigger past its word's start, 1/2 point (trig_place.v's upper bits)
    input     [AW-1:0]   total,         // averages: the points, or with two channels twice that; at least 1
    output reg           req,           // record_port's third side
    output reg [AW-1:0]  addr,
    input                gnt,
    input                val,           // 3 clocks after its grant
    input      [15:0]    rdata,
    output reg           we,
    output reg [AW-1:0]  waddr,
    output reg [15:0]    wdata,
    output               busy,
    output reg           done,          // one clock: the average is whole
    output reg [15:0]    count,         // captures in it, staying at FFFF
    output reg           full           // N or more, from the clock after done
);
    localparam signed [3:0] MARGIN = 4'sd4;     // points captured before the record's first: place is -1 to 2 points

    // The nearest sample to the trigger: the capture's byte that goes into average 0
    wire signed [3:0]    near = $signed(place[3:1]) + $signed({3'd0, place[0]}) + MARGIN;
    wire [3:0]           skip = two ? {near[2:0], 1'b0} : near;
    reg [2:0]            g;             // this walk's shift: the bits of count, at most log2n
    wire [2:0]           bits = count[15:4] != 12'd0 ? 3'd5 : count[3] ? 3'd4 : count[2] ? 3'd3 :
                                {1'b0, count[1], count[0] && !count[1]};

    // Reads: a capture word, then the averages of its two samples; 3 clocks for 2 averages
    reg  [AW-2:0] cap, sum;             // the next address of each
    reg  [AW-1:0] left;                 // averages to ask for, the one asked included
    reg           is_cap, high;         // what is asked: a capture word, or the average of its high byte
    reg  [2:0]    f_cap, f_high;        // the same for the words on the way
    reg           was_real;
    // Arithmetic: avg += (256 x sample - avg + half) >> g, 4 clocks from the average's word to its write
    reg  [15:0]   word, old1, old2, old3;
    reg  [7:0]    smp;
    reg  signed [16:0] dif, rounded;
    reg  [2:0]    v;
    reg  [5:0]    half;
    wire signed [16:0] step = rounded >>> g;
    wire          unused = &{1'b0, step[16]};
    reg  [AW-1:0] todo;                 // averages to write
    reg  [AW-2:0] wr_at;
    assign busy = todo != {AW{1'b0}};
    initial begin
        {req, addr, we, waddr, wdata, done, count, full} = {1'b0, {AW{1'b0}}, 1'b0, {AW{1'b0}}, 34'd0};
        {g, cap, sum, left, is_cap, high, f_cap, f_high, was_real} = {3'd0, {(3 * AW - 2){1'b0}}, 9'd0};
        {word, old1, old2, old3, smp, dif, rounded, v, half} = 115'd0;
        {todo, wr_at} = {(2 * AW - 1){1'b0}};
    end
    always @(posedge clk) begin
        {done, we} <= 2'b00;
        if (gnt) begin
            is_cap <= !is_cap && high;
            addr   <= !is_cap && high ? {1'b1, cap} : {1'b0, sum};
            if (!is_cap && high) cap <= cap + 1'b1;
            else sum <= sum + 1'b1;
            if (!is_cap) begin
                high <= !high;
                left <= left - 1'b1;
                if (left == {{(AW - 1){1'b0}}, 1'b1}) req <= 1'b0;
            end
        end
        f_cap  <= {f_cap[1:0], is_cap};
        f_high <= {f_high[1:0], high};
        if (val && f_cap[2]) word <= rdata;
        v    <= {v[1:0], val && !f_cap[2] && busy};    // not what a restart left on the way
        old1 <= rdata;
        smp  <= f_high[2] ? word[15:8] : word[7:0];
        {old2, old3} <= {old1, old2};
        dif  <= $signed({smp[7], smp, 8'd0}) - $signed({old1[15], old1});
        rounded <= dif + $signed({11'd0, half});        // at most half a step past 256 x sample: no overflow
        if (v[2]) begin
            we    <= 1'b1;
            waddr <= {1'b0, wr_at};
            wdata <= old3 + step[15:0];
            wr_at <= wr_at + 1'b1;
            todo  <= todo - 1'b1;
            if (todo == {{(AW - 1){1'b0}}, 1'b1}) begin
                done  <= 1'b1;
                count <= !was_real ? 16'd0 : count == 16'hFFFF ? count : count + 16'd1;
            end
        end
        full <= |(count >> log2n);
        if (go) begin
            g      <= !real_trg || count == 16'd0 ? 3'd0 : bits > log2n ? log2n : bits;
            was_real <= real_trg;
            req    <= 1'b1;
            is_cap <= 1'b1;
            addr   <= {1'b1, first + {{(AW - 4){1'b0}}, skip[3:1]}};
            cap    <= first + {{(AW - 4){1'b0}}, skip[3:1]} + 1'b1;
            high   <= skip[0];
            {sum, wr_at} <= {(2 * AW - 2){1'b0}};
            {left, todo} <= {2{total}};
        end
        half <= 6'd1 << g >> 1;
        if (rst || restart) begin
            {req, we, v, done, full} <= 7'd0;
            count <= 16'd0;
            todo  <= {AW{1'b0}};
        end
    end
endmodule
