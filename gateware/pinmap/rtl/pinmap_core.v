// Finds which ball follows which MCU bus line, then answers the MCU over the lines found (docs/gateware-pinmap.md).
// While mapping, every ball is an input. Data balls are driven only once armed, and only with NE and NOE low.
module pinmap_core #(
    parameter N = 181,              // balls; the first 27 can be driven
    parameter IDLE_BITS = 24,       // armed ends this many bits' worth of clocks after the last access
    parameter ALONE_BITS = 32       // and the golden image is loaded this long after the last code: 46 to 84 s
) (
    input                 clk,      // the internal oscillator / 4: 51 to 94 MHz
    input                 ready,    // the clock is good
    input      [N-1:0]    pin,
    output     [26:0]     drv,
    output     [26:0]     oe,
    output reg            reload,   // one clock: load the image at reload_from << 16 of the configuration flash
    output reg [7:0]      reload_from
);
    localparam [7:0] LAST = N[7:0] - 8'd1;
    localparam [4:0] NE = 5'd24, NOE = 5'd25, NWE = 5'd26, GO = 5'd31;

    reg [7:0] por;
    initial por = 8'd0;
    wire rst = !por[7];
    reg [1:0] good;
    initial good = 2'd0;
    always @(posedge clk) begin
        good <= {good[0], ready};
        if (!good[1]) por <= 8'd0;
        else if (rst) por <= por + 8'd1;
    end

    reg [N-1:0] s0, s1;
    always @(posedge clk) begin
        s0 <= pin;
        s1 <= s0;
    end
    wire [255:0] pins  = {{(256 - N){1'b1}}, pin};
    wire [255:0] level = {{(256 - N){1'b1}}, s1};

    // One receiver visits the balls in turn. Each bit begins with a falling edge; low for the shorter part of it is a 1,
    // so no clock rate matters. A code is D4, the line, its complement, and counts when it came twice in a row
    reg  [7:0]  ball;
    reg  [15:0] dwell;
    reg  [12:0] low, high;
    reg  [5:0]  bits;
    reg  [47:0] code;
    reg         pick, prev, begun, hit;
    reg  [1:0]  settle;
    wire        fall   = prev && !pick;
    wire [12:0] length = low + high;
    wire        usable = begun && length >= 13'd64;
    wire        dull   = low[12] || high[12];       // no edge for 4096 clocks
    wire        armed_go;
    reg         armed, clear;
    wire        next   = dull || &dwell || hit;
    always @(posedge clk) begin
        pick <= level[ball];
        prev <= pick;
        hit  <= 1'b0;
        if (rst || clear || armed || next || settle != 2'd0) begin
            settle <= rst || clear || armed || next ? 2'd3 : settle - 2'd1;
            dwell  <= 16'd0;
            low    <= 13'd0;
            high   <= 13'd0;
            bits   <= 6'd0;
            begun  <= 1'b0;
            if (rst || clear) ball <= 8'd0;
            else if (next && settle == 2'd0 && !armed) ball <= ball == LAST ? 8'd0 : ball + 8'd1;
        end else begin
            dwell <= dwell + 16'd1;
            if (fall) begin
                begun <= 1'b1;
                low   <= 13'd1;
                high  <= 13'd0;
                code  <= {code[46:0], low < high};
                bits  <= !usable ? 6'd0 : bits == 6'd48 ? bits : bits + 6'd1;
            end else if (pick) high <= high + 13'd1;
            else low <= low + 13'd1;
            hit <= bits == 6'd48 && code[47:24] == code[23:0] && code[23:16] == 8'hD4 && code[15:8] == ~code[7:0] &&
                   code[15:13] == 3'd0 && !hit;
        end
    end

    // What was found: a ball per line, a line per drivable ball
    reg  [7:0]  map [0:31];
    reg  [26:0] seen, twice;
    reg  [26:0] is_data;
    reg  [3:0]  which [0:26];
    reg  [7:0]  found;              // the ball the hit belongs to: `ball` moves on with it
    reg  [4:0]  line;
    reg         take;
    always @(posedge clk) begin
        take  <= hit && !armed && !clear && !rst;
        found <= ball;              // sampled while hit is high, before ball changes
        line  <= code[12:8];
    end
    assign armed_go = take && line == GO && &seen && found == map[NWE];
    integer i;
    always @(posedge clk) begin
        if (take && line <= NWE) begin
            if (!seen[line]) begin
                map[line]  <= found;
                seen[line] <= 1'b1;
                if (line < 5'd16 && found < 8'd27) begin
                    is_data[found[4:0]] <= 1'b1;
                    which[found[4:0]]   <= line[3:0];
                end
            end else if (map[line] != found) twice[line] <= 1'b1;
        end
        if (rst || clear) begin
            seen    <= 27'd0;
            twice   <= 27'd0;
            is_data <= 27'd0;
            for (i = 0; i < 32; i = i + 1) map[i] <= 8'hFF;
            for (i = 0; i < 27; i = i + 1) which[i] <= 4'd0;
        end
    end

    // The bus over the balls found. NE and NOE switch the drivers directly, so they let go as fast as the MCU expects
    wire drive = armed && !pins[map[NE]] && !pins[map[NOE]];
    reg  [7:0]  a, ra;
    reg  [15:0] d, wd, rd;
    reg         ne, nwe, nwe1;
    always @(posedge clk) begin
        for (i = 0; i < 8; i = i + 1) a[i] <= level[map[5'd16 + i[4:0]]];
        for (i = 0; i < 16; i = i + 1) d[i] <= map[i] < 8'd27 && level[{3'd0, map[i][4:0]}];
        ne   <= level[map[NE]];
        nwe  <= level[map[NWE]] || level[map[NE]];
        nwe1 <= nwe;
        ra   <= a;
        wd   <= d;
    end
    wire wr = armed && nwe && !nwe1;    // ra and wd still hold the last clock of NWE low

    reg [IDLE_BITS:0] idle;
    always @(posedge clk) begin
        clear <= armed && idle[IDLE_BITS];
        if (!armed || !ne || !level[map[NWE]]) idle <= 0;    // the go code on NWE counts as life too
        else idle <= idle + 1'b1;
        if (armed_go) armed <= 1'b1;
        if (rst || (armed && idle[IDLE_BITS])) armed <= 1'b0;
    end

    // Stock's outputs see only weak pulls meanwhile, so this gateware doesn't stay when nobody maps
    reg  [ALONE_BITS:0] alone;
    wire give_up = &alone[ALONE_BITS-1:0] && !alone[ALONE_BITS];
    always @(posedge clk)
        if (rst || hit) alone <= 0;
        else if (!alone[ALONE_BITS]) alone <= alone + 1'b1;

    // One ball at a time: clocks, clocks it was high, falling edges
    reg  [7:0]  sel;
    reg  [15:0] scratch;
    reg         run, probe, probe1;
    reg  [31:0] clocks, highs, falls;
    always @(posedge clk) begin
        reload <= wr && ra == 8'h11 && wd == 16'hB007;
        probe  <= level[sel];
        probe1 <= probe;
        if (run) begin
            clocks <= clocks + 32'd1;
            if (probe) highs <= highs + 32'd1;
            if (probe1 && !probe) falls <= falls + 32'd1;
        end
        if (wr) case (ra)
            8'h06: scratch <= wd;
            8'h08: sel     <= wd[7:0];
            8'h10: reload_from <= wd[7:0];
            8'h09: begin
                run <= wd[0];
                if (wd[0]) begin
                    clocks <= 32'd0;
                    highs  <= 32'd0;
                    falls  <= 32'd0;
                end
            end
            default: ;
        endcase
        if (give_up) begin
            reload      <= 1'b1;
            reload_from <= 8'h0D;
        end
        if (rst || clear) begin
            run     <= 1'b0;
            reload  <= 1'b0;
            reload_from <= 8'h0D;                                       // the golden image
            sel     <= 8'd0;
            scratch <= 16'd0;
        end
    end

    always @(posedge clk)
        if (a[7]) rd <= {~a, a};                                            // checks the address lines
        else if (a[7:5] == 3'b010) rd <= {map[a[4:0]], map[a[4:0]]};        // twice, so one dead data line hides nothing
        else case (a)
            8'h00: rd <= 16'h464D;                                          // "FM", then its complement
            8'h01: rd <= 16'hB9B2;
            8'h02: rd <= 16'd2;
            8'h03: rd <= {8'd0, N[7:0]};
            8'h04: rd <= seen[15:0];
            8'h05: rd <= twice[15:0];
            8'h06: rd <= scratch;
            8'h07: rd <= {5'd0, twice[26:16]};
            8'h08: rd <= {8'd0, sel};
            8'h09: rd <= {15'd0, run};
            8'h0A: rd <= clocks[15:0];
            8'h0B: rd <= clocks[31:16];
            8'h0C: rd <= highs[15:0];
            8'h0D: rd <= highs[31:16];
            8'h0E: rd <= falls[15:0];
            8'h0F: rd <= falls[31:16];
            8'h10: rd <= {8'd0, reload_from};
            default: rd <= 16'd0;
        endcase

    genvar g;
    generate
        for (g = 0; g < 27; g = g + 1) begin : pad
            assign oe[g]  = drive && is_data[g];
            assign drv[g] = rd[which[g]];
        end
    endgenerate
endmodule
