// The generator at stock's registers (docs/gateware-registers.md, "The generator"): DDS, table, square, pulse, 5B,
// the PWMs of 54 and 56. Not playing (off, shut, locked, reset, no clock) the DAC's code is 2000, as stock's; shut,
// locked or in reset the rest is stock's off too: E6 high, 54 as it was, 56 at GEN_ZERO's code for 0 V.
`include "fh_regs.vh"
module gen #(
    parameter [13:0] PWM_CLKS = 14'd12_500          // stock's period for 54 and 56: their values are counts of it
) (
    input             clk,
    input             rst,
    input             alive,        // the PLL's lock, straight from it
    input             open,         // the lock's group
    input             wr,           // wr_hw: only while unlocked
    input      [7:0]  wa,
    input      [15:0] wd,
    input      [7:0]  ra,
    input             rd_end,
    input             pulse,        // trigger out's, engine 5's samples
    input             by_phase,     // cycle is the phase's first half, not where the sample is above its middle
    output reg        cycle,        // high once a period while it plays, low else
    output reg [15:0] rd,
    output reg [13:0] pin_dac,
    output reg        pin_off,      // E6: B8's bit 0
    output reg        pin_range,    // C5: 54's PWM
    output reg        pin_offset    // D5: 56's PWM
);
    localparam [13:0] MID = 14'h2000;
    wire take = wr && open;

    // Settings. A 48-bit value is taken whole with its high word
    reg [15:0] s0, s1, s2, h0, h1, h2, l0, l1, l2, duty, amp, range, offset;
    reg [15:0] zero;                                // GEN_ZERO: set by configuration and the MCU only, never by a reset
    reg [47:0] step, half_hi, half_lo;
    reg        any_hi, any_lo;                      // half_hi, half_lo are not 0
    reg [3:0]  engine;
    reg        on, off;
    initial begin
        {s0, s1, s2, h0, h1, h2, l0, l1, l2, amp} = {10{16'd0}};
        range  = `FH_GEN_RANGE;
        offset = `FH_GEN_ZERO;
        zero   = `FH_GEN_ZERO;
        duty = 16'h8000;
        {step, half_hi, half_lo} = {3{48'd0}};
        {any_hi, any_lo} = 2'b00;
        engine = 4'd0;
        on  = 1'b0;
        off = 1'b1;
        pin_dac = MID;
    end

    reg live;
    initial live = 1'b0;
    always @(posedge clk or negedge alive)
        if (!alive) live <= 1'b0;
        else live <= open && !rst;
    wire run = live && on;

    // The table: written at pos through its own port; read by the DDS while playing, else at pos for the bus
    reg  [12:0] pos, waddr, addr;
    reg         wrap, we;
    reg  [13:0] wdata;
    wire [13:0] q;
    initial {pos, waddr, addr, wrap, we, wdata} = {39'd0, 2'b00, 14'd0};

    always @(posedge clk) begin
        we    <= take && wa == `R_GEN_TABLE;
        waddr <= pos;
        wdata <= wd[13:0];
        if (take && wa == `R_GEN_TABLE) begin
            pos  <= pos + 13'd1;
            wrap <= wrap || &pos;
        end
        if (rd_end && ra == `R_GEN_TABLE && !run) pos <= pos + 13'd1;
        if (take) case (wa)
            `R_GEN_STEP0:   s0 <= wd;
            `R_GEN_STEP1:   s1 <= wd;
            `R_GEN_STEP2:   begin
                s2   <= wd;
                step <= {wd, s1, s0};
            end
            `R_GEN_TABLE_RST: begin
                pos  <= 13'd0;
                wrap <= 1'b0;
            end
            `R_GEN_HIGH0:   h0 <= wd;
            `R_GEN_HIGH1:   h1 <= wd;
            `R_GEN_HIGH2:   begin
                h2      <= wd;
                half_hi <= {wd, h1, h0};
                any_hi  <= {wd, h1, h0} != 48'd0;
            end
            `R_GEN_LOW0:    l0 <= wd;
            `R_GEN_LOW1:    l1 <= wd;
            `R_GEN_LOW2:    begin
                l2      <= wd;
                half_lo <= {wd, l1, l0};
                any_lo  <= {wd, l1, l0} != 48'd0;
            end
            `R_GEN_ENGINE:  engine <= wd[3:0];
            `R_GEN_DUTY:    duty   <= wd;
            `R_GEN_ON:      on     <= wd[0];
            `R_GEN_OFF:     off    <= wd[0];
            `R_GEN_RANGE:   range  <= wd;
            `R_GEN_AMP:     amp    <= wd;
            `R_GEN_OFFSET:  offset <= wd;
            `R_GEN_ZERO:    zero   <= wd;
            default: ;
        endcase
        if (!open || rst) begin                     // shut: stock's off, at 0 V; opening changes no line by itself
            on     <= 1'b0;
            off    <= 1'b1;
            offset <= zero;
        end
        if (rst) begin
            {s0, s1, s2, h0, h1, h2, l0, l1, l2, amp} <= {10{16'd0}};
            duty <= 16'h8000;
            {step, half_hi, half_lo} <= {3{48'd0}};
            {any_hi, any_lo} <= 2'b00;
            engine <= 4'd0;
            pos  <= 13'd0;
            wrap <= 1'b0;
            we   <= 1'b0;
        end
    end

    // The phase rests at 0 while not playing. Square (engine 1): at 0 and at a half it stops for HIGH or LOW + 1 clocks
    reg  [47:0] p, hold;
    wire [47:0] n = p + step;
    wire        square = engine == 4'd1;
    reg         holds;                              // hold is not 0, found a clock ahead (timing)
    initial {p, hold, holds} = 97'd0;
    always @(posedge clk)
        if (!run) begin
            p    <= 48'd0;
            {hold, holds} <= {half_lo, any_lo};
        end else if (!square) begin                 // no hold left over for a later change to square
            p    <= n;
            {hold, holds} <= 49'd0;
        end else if (holds) {hold, holds} <= {hold - 48'd1, hold != 48'd1};
        else if (n[47] != p[47]) begin
            p    <= {n[47], 47'd0};
            {hold, holds} <= n[47] ? {half_hi, any_hi} : {half_lo, any_lo};
        end else p <= n;

    // As stock's traced logic: sample x 5B / 65536 rounded down, plus (FFFF - 5B) / 8, so the output stays
    // centred: 8 clocks from the phase to the pad
    reg        hi1, hi2, hi3, cmp1, cmp2, cmp3, ext1, ext2;
    reg [3:0]  ph;                                  // the phase's first half, as far on as the sample
    reg [6:0]  play;
    reg [13:0] smp;
    reg [13:0] ma;
    reg [15:0] mb;
    reg [29:0] m1, m2;
    reg [12:0] o1, o2, o3;                          // (FFFF - 5B) / 8 beside the product
    wire [15:0] less = 16'hFFFF - amp;
    initial {ext1, ext2, ph, cycle} = 7'd0;
    initial {hi1, hi2, hi3, cmp1, cmp2, cmp3, play, smp, ma, mb, m1, m2, o1, o2, o3} =
            {6'd0, 7'd0, 14'd0, 14'd0, 16'd0, 60'd0, 39'd0};
    always @(posedge clk) begin
        addr <= run ? p[47:35] : pos;
        {hi1, hi2, hi3} <= {p[47:32] < duty, ext2 ? ext1 : hi1, hi2};
        {ext1, ext2} <= {pulse, engine == 4'd5};
        {cmp1, cmp2, cmp3} <= {engine == 4'd4 || engine == 4'd5, cmp1, cmp2};
        ph    <= {ph[2:0], !p[47]};
        cycle <= play[3] && live && (by_phase ? ph[3] : smp[13]);
        smp  <= cmp3 ? {14{hi3}} : q;
        ma   <= smp;
        mb   <= amp;
        o1   <= less[15:3];
        m1   <= ma * mb;
        m2   <= m1;
        {o2, o3} <= {o1, o2};
        play <= {play[5:0], run};          // run as the phase passes each stage
    end
    always @(posedge clk or negedge alive)
        if (!alive) pin_dac <= MID;
        else pin_dac <= play[6] && live ? m2[29:16] + {1'b0, o3} : MID;
    wire unused = &{1'b0, m2[15:0], less[2:0]};         // the product's fraction, the eighths dropped

    genvar i;
    generate
        for (i = 0; i < 14; i = i + 1) begin : bit_
`ifdef YOSYS
            (* ram_style = "block" *)               // TD's own names for its blocks are unknown to Yosys
`else
            (* ram_style = "bram" *)
`endif
            reg mem [0:8191];
            reg r, o;
            initial {r, o} = 2'b00;
            always @(posedge clk) begin
                if (we) mem[waddr] <= wdata[i];
                r <= mem[addr];
                o <= r;
            end
            assign q[i] = o;
        end
    endgenerate

    // 54 and 56: high while the count is below the value, taken over at a period's start, as stock's
    reg [13:0] count;
    reg [15:0] run54, run56;
    reg [1:0]  pwm;
    initial {count, run54, run56, pwm} = {14'd0, `FH_GEN_RANGE, `FH_GEN_ZERO, 2'b00};
    always @(posedge clk) begin
        count <= count == PWM_CLKS - 14'd1 ? 14'd0 : count + 14'd1;
        if (count == PWM_CLKS - 14'd1) begin
            run54 <= range;
            run56 <= offset;
        end
        pwm <= {{2'b00, count} < run56, {2'b00, count} < run54};
    end
    // The PWMs run on whatever clock there is, locked or not: a share of a period is the same voltage at any rate.
    // With no clock at all they stand as they were; E6 goes high by itself
    initial {pin_off, pin_range, pin_offset} = 3'b100;
    always @(posedge clk) {pin_offset, pin_range} <= pwm;
    always @(posedge clk or negedge alive)
        if (!alive) pin_off <= 1'b1;
        else pin_off <= !live || off;

    always @(posedge clk)
        case (ra)
            `R_GEN_STEP0:     rd <= s0;
            `R_GEN_STEP1:     rd <= s1;
            `R_GEN_STEP2:     rd <= s2;
            `R_GEN_TABLE_RST: rd <= {wrap, 2'd0, pos};
            `R_GEN_TABLE:     rd <= run ? 16'd0 : {2'd0, q};
            `R_GEN_HIGH0:     rd <= h0;
            `R_GEN_HIGH1:     rd <= h1;
            `R_GEN_HIGH2:     rd <= h2;
            `R_GEN_LOW0:      rd <= l0;
            `R_GEN_LOW1:      rd <= l1;
            `R_GEN_LOW2:      rd <= l2;
            `R_GEN_ENGINE:    rd <= {12'd0, engine};
            `R_GEN_DUTY:      rd <= duty;
            `R_GEN_ON:        rd <= {15'd0, on};
            `R_GEN_OFF:       rd <= {15'd0, off};
            `R_GEN_RANGE:     rd <= range;
            `R_GEN_AMP:       rd <= amp;
            `R_GEN_OFFSET:    rd <= offset;
            `R_GEN_ZERO:      rd <= zero;
            default:          rd <= 16'd0;
        endcase
endmodule
