// Captures: windows of samples into a ring until DELAY + POST words from the trigger's on are in (roll: without end);
// one a start, or with REPEAT one after another, every setting taken at the start. docs/gateware-registers.md: formats.
// Segments: each record in a slot of its own, with a table entry. A region is (mask, base): addresses wrap in the mask.
`include "fh_regs.vh"
// ORDERS: the filters high resolution has, bit 0 the plain sum, bit 1 CIC2, bit 2 CIC3 (docs/gateware-cic.md)
module acquire #(parameter AW = 15, parameter [2:0] ORDERS = `FH_HIRES_ORDERS, parameter CIC_W = 48) (
    input                   clk,
    input                   rst,
    input                   wr,
    input             [7:0] wa,
    input            [15:0] wd,
    input             [7:0] ra,
    input                   rd_end,         // a read has ended: ACQ_COUNT's halves
    input                   rd_busy,        // a read is under way at ra
    input                   gen_cycle,      // the generator's cycle, a source of triggers
    output reg              trg_out,        // one clock: a capture took a real or a forced trigger
    input                   p_busy,         // a trace pass reads the region below
    input          [AW-1:0] p_mask,
    input          [AW-1:0] p_base,
    output reg       [15:0] rd,
    input signed      [7:0] s_a,
    input signed      [7:0] s_b,
    output reg              we,
    output         [AW-1:0] waddr,
    output reg       [15:0] wdata,
    // The record shown and read: the last complete one, kept in its half of the ring while the next fits the other
    output reg     [AW-1:0] first,      // the ring address of its oldest word
    output reg              rec_ok,     // there is one
    output reg     [AW-1:0] rec_mask,   // readers' addresses wrap inside its region
    output reg     [AW-1:0] rec_base,
    output reg              rec_one,    // its format, for the traces
    output reg              rec_hires,
    output reg              rec_src,
    output reg              rec_peak,
    output reg        [8:0] rec_unit,   // a count in its points: 256, or the samples a high-resolution sum takes if fewer
    output           [7:0]  hyst_now,   // TRG_HYST as written, for the frequency counters
    output reg       [AW:0] rec_len,    // its words (roll: the ring's)
    output reg              rec_wrap,   // roll, the ring written through: its words run on across its end
    output reg              rec_new,    // one clock: the shown record changed (completed, or a begin wrote over it)
    output reg              w_begin,    // one clock: a capture begins writing, into the region below
    output         [AW-1:0] w_mask,
    output         [AW-1:0] w_base,
    output signed    [10:0] rec_place,  // the shown record's trigger past its word's start, 1/256 point (trig_place.v)
    output                  rec_placed, // it is: a few clocks after the record completed
    output                  more_to_come,   // captures repeat: the shown record isn't the last
    output                  v_req,      // averaging's reads: record_port's third side
    output         [AW-1:0] v_addr,
    input                   v_gnt,
    input                   v_val,
    input            [15:0] rdata
);
    localparam IDLE = 3'd0, PREP = 3'd1, FILL = 3'd2, ARMED = 3'd3, POST = 3'd4, DONE = 3'd5;
    localparam [16:0] SIZE = 17'd1 << AW;
    localparam [AW-1:0] ALL = {AW{1'b1}}, HALF = ALL >> 1;
    reg  rec_split, rec_bank;               // it sits in half rec_bank

    // As written, and as the running capture uses them
    reg [9:0]  mode_w;                      // bit 8: segments, 9: averaging
    localparam CIC = ORDERS != 3'b001;      // else the plain sum below, without cic.v
    localparam [5:0] SHIFT_MAX = CIC ? 6'd63 : 6'd31;
    reg [5:0]  shift_w, shift;
    reg [1:0]  order_w, settle_n, settle;   // the filter's order less 1; the windows that fill it before the first word
    reg [2:1]  order;                       // the capture's: bit 1 CIC2, bit 2 CIC3
    reg        cic_bad;
    reg [23:0] div_w, div;
    reg [15:0] pre_w, post_w;
    reg [23:0] delay_w;
    reg [31:0] wait_w;
    reg [12:0] trg_w, trg;                  // bits 1:0 edge, 2 channel, 3 generator, 6:4 kind, 12:8 AC
    reg [7:0]  level_w, level, hyst_w, hyst, level2_w, level2;
    assign hyst_now = hyst_w;
    reg [1:0]  cond_w, cond;
    reg [31:0] t1_w, t1, t2_w, t2, hold_w, hold;
    reg [15:0] count_w, count;
    reg        one, ilv, peak, src, auto_on, hires, roll;
    reg        repeats, again, cont;        // a capture after each; one clock: the next; it follows the last by itself
    reg        wsplit, wbank, ready_d;      // this capture writes half wbank only; the last clock's ready
    reg [AW-1:0] wmask, wbase;              // its region
    reg [AW-1:0] cfirst, wpos;              // its oldest word, to be wrapped, and the write address
    assign waddr = wpos;
    reg        wall;                        // this begin gives up all of the memory, whatever it writes first
    assign {w_mask, w_base} = {wmask | {AW{wall}}, wbase & ~{AW{wall}}};

    // Segments: as written, as the run uses them, and the table
    reg [7:0]  n_w, n, n_less;              // N; one less
    reg [2:0]  k_w, k, rec_k;               // the slot's words: 128 << k; the shown segment's
    reg        ring_w, ring, seg, seg_bad, rec_seg;
    reg [7:0]  slot;                        // the next capture's, and where it starts
    reg [AW-1:0] sbase;
    reg        slot_end, last_one;          // slot is N, the spare one's number; N captures are in, and no ring
    reg [47:0] now, stamp;                  // clocks since the run's first window; at the trigger's sample
    reg        now_clr, acc1;
    reg        ent, ent_we, ent_end;        // an entry's words 1-7 are written; we is an entry's; all of it is in
    reg [2:0]  ent_i;
    reg [7:0]  ent_slot, kept, newest, kept_s, newest_s;    // _s: still while SEG_DONE is read
    reg [31:0] segs, segs_s, segs_rd;       // segments complete; _rd: as that read ended
    reg [AW-1:0] show_first, show_base;
    reg [10:0] show_place;
    reg        show_real, showing, placed_show;     // rec_place is SEG_PLACE's
    reg [7:0]  n_max;
    always @(*)                             // N + 1 slots and entries of 8 words in 32K
        case (k_w)
            3'd0:    n_max = 8'd239;
            3'd1:    n_max = 8'd123;
            3'd2:    n_max = 8'd62;
            3'd3:    n_max = 8'd30;
            3'd4:    n_max = 8'd14;
            3'd5:    n_max = 8'd6;
            3'd6:    n_max = 8'd2;
            default: n_max = 8'd0;
        endcase
    wire [16:0] slot_w = 17'd128 << k_w, smask = slot_w - 17'd1;
    wire [22:0] show_at = {15'd0, wd[7:0]} << ({1'b0, rec_k} + 4'd7);
    wire [AW+10:0] entry = {ALL, ~slot, 3'd0};
    wire        unused_seg = &{1'b0, smask[16:AW], show_at[22:AW], entry[AW+10:AW]};

    // Averaging: captures into the upper half, two samples a word; after each, average.v brings the record, in the lower,
    // nearer to it. So the capture has half the record's words, and 8 points more: the walk starts at the nearest sample
    reg [2:0]  al_w, al;                    // log2 N
    reg        a1_w, a1_n, avg, avg_bad;    // stop with N in; the running capture is averaged
    reg        walking, v_go, v_done_d;     // from a capture's end to its walk's; the walk starts; a clock after its end
    reg [15:0] pre_c, post_c;               // the capture's words, from the record's
    wire       v_we, v_busy, v_done, v_full;
    wire [AW-1:0] v_waddr;
    wire [15:0] v_wdata, v_count;

    reg [31:0] written;                     // words since the start
    reg [31:0] cnt;                         // written, still while COUNT0 is read
    reg [15:0] cnt_hi;                      // and its high half, as COUNT0's read ends

    reg [2:0]  state, prep;
    reg        start, stop, force_now, refused, real_trg, lane_b;
    reg [16:0] total;
    reg        started;                     // one clock after start: refused is known
    wire       begin_now = started && !refused && !stop && !start;    // a new start's own comes a clock later
    reg [24:0] sub, trg_sub;        // clocks since the window's first
    wire       run = state == FILL || state == ARMED || state == POST;

    // Serial triggers, kind 7: the receiver's hit goes the generator's cycle's way, a rise from -64 to 64 seen as an edge.
    // Its setup is the captures', taken at a start; one that changes the frame, bit time, channel or polarity restarts it
    reg [15:0] ser_w, ser;
    reg [7:0]  ser_lev, ser_hyst;
    reg        ser_on, ser_inv, ser_diff, ser_bad, ser_rst;
    wire       ser_hit;
    wire       ser_kind = trg_w[6:4] == 3'd7;
    initial {level, hyst} = 16'd0;         // serial sets a bit of each: TD would start those at 1
    initial {ser_w, ser, ser_lev, ser_hyst, ser_on, ser_inv, ser_diff, ser_bad, ser_rst} = 53'd0;
    trig_uart uart_i (.clk(clk), .rst(rst || !ser_on || ser_rst), .s(ilv || trg[2] ? s_b : s_a), .inv(ser_inv),
                      .level(ser_lev), .hyst(ser_hyst), .setup(ser), .cond(cond), .bit_time(t2), .idle(t1),
`ifdef FH_I2C_LINES
                      .s2(trg[2] ? s_a : s_b), .level2(level2),
`endif
                      .nth(count), .hit(ser_hit));

    wire       fire, fire_b, busy;
    wire       unused_trg = &{1'b0, trg[7]};            // TRG_MODE's free bit
    // The generator's cycle, later by TRG_GEN_DELAY clocks, so that it comes with its own signal through the ADC
    reg        cyc [0:63];              // its last 64 clocks, the next one's place cyc_w
    reg [5:0]  cyc_at, cyc_w;
    wire [5:0] cyc_r = cyc_w + ~cyc_at; // cyc_at 0: the clock before
    integer    ci;
    reg        cyc_q, forced;
    initial begin
        {cyc_at, cyc_w, cyc_q, forced, trg_out} = 15'd0;
        for (ci = 0; ci < 64; ci = ci + 1) cyc[ci] = 1'b0;
    end
    always @(posedge clk) begin
        cyc[cyc_w] <= gen_cycle;
        cyc_w <= cyc_w + 6'd1;
        cyc_q <= cyc[cyc_r];
        if (wr && wa == `R_TRG_GEN_DELAY) cyc_at <= wd[5:0];
        if (rst) cyc_at <= 6'd0;
    end
    wire [7:0] back;
    reg        auto_hit;
    wire accept = state == ARMED && !stop && (fire || force_now || auto_hit);
    // The trigger forgets until a clock before the first window: its pipeline is longer than the samples'. Not between
    // captures that repeat: holdoff, the AC mean and the Nth edge run on
    trigger trg_i (.clk(clk), .clear(rst || (state == PREP && prep != 3'd0 && !cont)), .edge_sel(trg[1:0]), .src(trg[2]),
                   .ilv(ilv), .gen_src(trg[3]), .gen_high(ser_on ? ser_hit : cyc_q),
                   .kind(trg[6:4]),
                   .cond(cond), .ac(trg[12:8]), .level(level), .level2(level2), .hyst(hyst), .t1(t1), .t2(t2),
                   .hold(hold), .count(count), .s_a(s_a), .s_b(s_b), .fire(fire), .fire_b(fire_b), .accept(accept),
                   .back(back), .busy(busy));

    // The trigger's 5 clocks; lo and hi are the smaller and larger of both lanes when they are one signal
    reg signed [7:0] a1, b1, a3, b3, a4, b4, a2, b2, a, b, lo, hi;
    wire signed [7:0] x2 = src ? b2 : a2;
    wire b_less = b2 < a2;
    initial {a1, b1, a3, b3, a4, b4, a2, b2, a, b, lo, hi} = 96'd0;     // cic.v's sums are never cleared: no x into them
    always @(posedge clk) begin
        a1 <= s_a;
        b1 <= s_b;
        a3 <= a1;
        b3 <= b1;
        a4 <= a3;
        b4 <= b3;
        a2 <= a4;
        b2 <= b4;
        a  <= one ? x2 : a2;
        b  <= b2;
        lo <= (ilv && b_less) ? b2 : one ? x2 : a2;
        hi <= (ilv && !b_less) ? b2 : one ? x2 : a2;
    end

    reg           rec_real, placed_d, rep_bad;
    reg  [8:0]    unit;                     // the running capture's rec_unit
    wire [24:0]   unit_w = mode_w[1:0] == 2'd1 ? {1'b0, div_w} : {div_w, 1'b0};     // interleaved: both halves' samples
    reg  [15:0]   records;

    // Windows
    reg  [23:0]   left;
    reg           last, half, fresh, full, twice;   // last clock of a half window; fresh: the half's first
    reg  [AW-1:0] win;                      // the ring address of this window's first word
    wire          pair = (peak || hires) && !one;   // two words a window
    wire          win_end = last && (half || !twice);
    wire [1:0]    words = pair ? 2'd2 : 2'd1;
    wire [AW-1:0] win_next = win + {{(AW-2){1'b0}}, words};
    reg  [15:0]   pre_n, post_n;
    reg  [15:0]   tot_n;                      // the record's words: at most SIZE, more is refused
    reg           waiting;                    // a begun capture waits in PREP for the pass reading where it would write
    reg           n_split;                    // the capture fits half the ring: set at its start, off the bus's path
    wire          n_bank  = n_split && rec_ok && rec_split && !rec_bank;
    reg  [AW-1:0] n_mask;                     // the region it will write
    wire [AW-1:0] n_base  = seg ? sbase : {n_bank || avg, {(AW - 1){1'b0}}};
    wire          empties = (seg || avg) && !cont;    // a run of segments or averages begins
    wire          clash   = p_busy && (empties || ((n_base ^ p_base) & ~n_mask & ~p_mask) == {AW{1'b0}});
    // the shown record is written over, or all of the memory given up
    wire          loses   = empties || (!seg && !avg && (!n_split || !rec_ok || !rec_split));
    // a waiting begin goes when the pass is done; a new start or a stop drops it
    wire          wants   = begin_now || (waiting && !start && !(stop && state != DONE));
    wire          go_w    = wants && !clash;
    // go_w && loses, without n_base's way through clash: where loses holds and nothing empties, n_base is 0
    wire          gives   = wants && loses && !(p_busy && (empties || (p_base & ~n_mask & ~p_mask) == {AW{1'b0}}));
    reg  [15:0]   need, remain;             // words still to come before arming, and from the trigger's window on
    // The delay, in windows: DELAY words before POST's count begins; dly while they run (state POST)
    reg  [23:0]   dwin, dleft;
    reg           dw0, dw1, dw2, d1, dly;   // dwin is 0, 1, 2; dleft is 1
    reg  [AW-1:0] back_n;                   // PRE less DELAY: the trigger's word less the record's first
    wire          pair_w = (mode_w[2] || mode_w[5]) && mode_w[1:0] == 2'd0;
    wire [23:0]   dwin_w = pair_w || mode_w[9] ? {1'b0, delay_w[23:1]} : delay_w;
    wire [15:0]   base = remain, less = base - {14'd0, words};     // remain is post_n until the trigger (timing)
    wire [15:0]   after = win_end ? less : base;    // win_end only chooses: it comes late in the clock
    wire          after0 = base == (win_end ? {14'd0, words} : 16'd0);     // after == 0, without the carries
    reg  [31:0]   wait_n;

    initial begin                           // as the reset sets them
        div_w  = 24'd1;
        post_w = SIZE[15:0];
        wait_w = 32'd2500000;
        hyst_w = 8'd12;
        count_w = 16'd1;
        prep   = 3'd7;
        fresh  = 1'b1;
        {delay_w, dwin, dleft, dw0, dw1, dw2, d1, dly} = {72'd0, 5'b10000};
        back_n = {AW{1'b0}};
    end

    // Peak detect
    reg signed [7:0] amin, amax, bmin, bmax, held;
    wire       open = fresh && !half;
    wire signed [7:0] alo = (open || lo < amin) ? lo : amin, ahi = (open || hi > amax) ? hi : amax;
    wire signed [7:0] blo = (open || b < bmin) ? b : bmin,   bhi = (open || b > bmax) ? b : bmax;
    reg        more;
    reg [15:0] second;

    // High resolution: a window's sum, rounded, shifted right by SHIFT and clipped to 16 bits, three clocks later
    reg  signed [32:0] sa, sb;
    reg  signed [33:0] ha, hb, ra_, rb_, rnd;
    reg  signed [33:0] qa, qb;
    reg  [AW-1:0] hw, hw1, hw2;
    reg           hgo, hgo1, hgo2;
    wire          c_busy, c_we;             // cic.v's values, in the ring's order from cpos on
    wire [15:0]   c_q;
    reg  [AW-1:0] cpos;
    wire [AW-1:0] cpos_next = cpos + 1'b1;
    wire          ready = state == DONE && !busy && !hgo && !hgo1 && !hgo2 && !more && !c_busy;  // every word written
    wire signed [10:0] t_place;
    wire          t_ok;
    assign rec_place  = placed_show ? show_place : t_place;
    assign rec_placed = placed_show || t_ok;
    assign more_to_come = repeats;
    average #(.AW(AW)) avg_i (.clk(clk), .rst(rst), .restart(begin_now && !cont), .go(v_go), .real_trg(real_trg), .two(!one),
                              .log2n(al), .first(cfirst[AW-2:0]), .place(t_place[10:7]), .total(tot_n[AW-1:0]), .req(v_req),
                              .addr(v_addr), .gnt(v_gnt), .val(v_val), .rdata(rdata), .we(v_we), .waddr(v_waddr),
                              .wdata(v_wdata), .busy(v_busy), .done(v_done), .count(v_count), .full(v_full));
    wire          unused_avg = &{1'b0, v_busy};
    // A record is complete: a capture, or the first average of a run (later ones change the same record)
    wire          whole = avg ? v_done && !rec_ok : ready && !ready_d;
    // The trigger's place in the record just completed; a point takes DIV clocks, or with a window of both 2 DIV
    // CIC3's middle lies half a window before the sum's window, CIC2's on its first sample: SUB counts from there
    reg  [25:0]   sub2;                     // half clocks
    wire          cubic = CIC && order[2];
    wire [24:0]   per = (peak || hires) && twice ? {div, 1'b0} : {1'b0, div};
    initial sub2 = 26'd0;
    always @(posedge clk) sub2 <= {trg_sub, 1'b0} + {1'b0, per} - 26'd1;
    trig_place trg_at (.clk(clk), .rst(rst), .go(ready && !ready_d), .sub2(cubic ? sub2 : {trg_sub, 1'b0}), .lane(lane_b), .back(back),
                      .per(per), .place(t_place),
                      .ok(t_ok));
    wire signed [8:0]  inc_a = ilv ? lo + hi : $signed({a[7], a});
    wire signed [32:0] sum_a = (open ? 33'sd0 : sa) + {{24{inc_a[8]}}, inc_a};
    wire signed [32:0] sum_b = (open ? 33'sd0 : sb) + {{25{b[7]}}, b};
    generate if (CIC) begin : filter
        cic #(.W(CIC_W), .ORDERS(ORDERS)) cic_i (
            .clk(clk), .kill(start || (again && !stop)), .a(inc_a), .b(b),
            .strobe(hires && ((run && win_end) || (state == PREP && prep == 3'd0))), .take(run && settle == 2'd0),
            .two(!one), .order(order), .shift(shift), .we(c_we), .q(c_q), .busy(c_busy));
    end else begin : no_filter
        assign {c_we, c_q, c_busy} = 18'd0;
        wire unused = &{1'b0, order};
    end endgenerate
    // An order there isn't or that doesn't fit: interleaved; windows too short for cic.v's differences, too long for its sums
    localparam    LONG2 = (CIC_W - 8) / 2, LONG3 = (CIC_W - 8) / 3;     // log2 of the longest window
    wire [24:0]   win_w = mode_w[1:0] == 2'd0 ? {div_w, 1'b0} : {1'b0, div_w};
    wire          bad_w = CIC && mode_w[5] && order_w != 2'd0 &&
                          (mode_w[1:0] == 2'd2 || (order_w == 2'd1 && (!ORDERS[1] || win_w < 25'd3 || win_w >> LONG2 != 25'd0)) ||
                           (order_w == 2'd2 && (!ORDERS[2] || win_w < 25'd5 || win_w >> LONG3 != 25'd0)) || order_w == 2'd3);
    reg  [8:0]    unit_k;                   // N^K samples of a window of N, where fewer than 256
    always @(*)
        case ({order_w[1], win_w[3:0]})
            {1'b0, 4'd3}:  unit_k = 9'd9;
            {1'b0, 4'd4}:  unit_k = 9'd16;
            {1'b0, 4'd5}:  unit_k = 9'd25;
            {1'b0, 4'd6}:  unit_k = 9'd36;
            {1'b0, 4'd7}:  unit_k = 9'd49;
            {1'b0, 4'd8}:  unit_k = 9'd64;
            {1'b0, 4'd9}:  unit_k = 9'd81;
            {1'b0, 4'd10}: unit_k = 9'd100;
            {1'b0, 4'd11}: unit_k = 9'd121;
            {1'b0, 4'd12}: unit_k = 9'd144;
            {1'b0, 4'd13}: unit_k = 9'd169;
            {1'b0, 4'd14}: unit_k = 9'd196;
            {1'b0, 4'd15}: unit_k = 9'd225;
            {1'b1, 4'd5}:  unit_k = 9'd125;
            {1'b1, 4'd6}:  unit_k = 9'd216;
            default:       unit_k = 9'd256;
        endcase
    initial {order_w, settle_n, settle, order, cic_bad, cpos} = {9'd0, {AW{1'b0}}};
    initial begin
        {second, hw, hw1, hw2, hgo, hgo1, hgo2} = {16'd0, {(3 * AW){1'b0}}, 3'd0};
        {sa, sb, ha, hb, ra_, rb_, qa, qb, rnd} = {66'd0, 238'd0};
        {we, wpos, wdata} = {1'b0, {AW{1'b0}}, 16'd0};
        {first, cfirst, rec_ok, rec_split, rec_bank, rec_one, rec_hires, rec_src, rec_peak} = {{(2 * AW){1'b0}}, 7'd0};
        rec_len = {(AW + 1){1'b0}};
        {rec_new, w_begin, waiting, n_split, rec_wrap} = 5'b00000;
        {wsplit, wbank, wall, ready_d} = 4'd0;
        {cnt, cnt_hi} = 48'd0;
        {repeats, again, cont, rec_real, placed_d, records} = 21'd0;
        {unit, rec_unit} = {2{9'd256}};
        {n_mask, wmask, wbase, rec_mask, rec_base} = {{AW{1'b0}}, ALL, {AW{1'b0}}, ALL, {AW{1'b0}}};
        {n_w, n, n_less, k_w, k, rec_k, ring_w, ring, seg, seg_bad, rec_seg} = 38'd0;
        {slot, sbase, slot_end, last_one, now, stamp, now_clr, acc1} = {8'd0, {AW{1'b0}}, 100'd0};
        {ent, ent_we, ent_end, ent_i, ent_slot, kept, newest, kept_s, newest_s} = 46'd0;
        {segs, segs_s, segs_rd, show_first, show_base} = {96'd0, {(2 * AW){1'b0}}};
        {show_place, show_real, showing, placed_show} = 14'd0;
        {al_w, al, a1_w, a1_n, avg, avg_bad, walking, v_go, v_done_d, pre_c, post_c, tot_n} = 61'd0;
    end
    function [15:0] clip(input signed [33:0] v);
        clip = v > 34'sd32767 ? 16'h7FFF : v < -34'sd32768 ? 16'h8000 : v[15:0];
    endfunction

    always @(posedge clk) begin
        start <= 1'b0;
        stop  <= 1'b0;
        started <= (start || (again && !stop)) && !rst;
        again   <= (avg ? v_done_d && !(a1_n && v_full) : ready && !ready_d && !last_one) && repeats && !start && !stop;
        v_done_d <= v_done;
        v_go     <= walking && t_ok && !placed_d && !v_go;
        if (v_done || (begin_now && !cont)) walking <= 1'b0;
        else if (avg && ready && !ready_d) walking <= 1'b1;
        if (wr) case (wa)
            `R_ACQ_CMD: begin
                start <= wd[0];
                stop  <= wd[1];
                if (wd[2]) force_now <= 1'b1;
            end
            `R_ACQ_MODE:  mode_w <= wd[9:0];
            `R_AVG_SHIFT: {a1_w, al_w} <= {wd[8], wd[2:0]};
            `R_SEG_SETUP: {ring_w, k_w, n_w} <= wd[11:0];
            `R_SEG_FIRST: show_first <= wd[AW-1:0];
            `R_SEG_PLACE: {show_real, show_place} <= {wd[15], wd[10:0]};
            `R_ACQ_SHIFT: {order_w, shift_w} <= {wd[9:8] & {2{CIC}}, wd[5:0] & SHIFT_MAX};
            `R_ACQ_DIV0:  div_w[15:0] <= wd;
            `R_ACQ_DIV1:  div_w[23:16] <= wd[7:0];
            `R_ACQ_PRE:   pre_w <= wd;
            `R_ACQ_POST:  post_w <= wd;
            `R_ACQ_DELAY0: delay_w[15:0] <= wd;
            `R_ACQ_DELAY1: delay_w[23:16] <= wd[7:0];
            `R_ACQ_WAIT0: wait_w[15:0] <= wd;
            `R_ACQ_WAIT1: wait_w[31:16] <= wd;
            `R_TRG_MODE:  trg_w <= wd[12:0];
            `R_TRG_LEVEL2: level2_w <= wd[7:0];
            `R_TRG_COND:  cond_w <= wd[1:0];
            `R_TRG_T1_0:  t1_w[15:0] <= wd;
            `R_TRG_T1_1:  t1_w[31:16] <= wd;
            `R_TRG_T2_0:  t2_w[15:0] <= wd;
            `R_TRG_T2_1:  t2_w[31:16] <= wd;
            `R_TRG_HOLD0: hold_w[15:0] <= wd;
            `R_TRG_HOLD1: hold_w[31:16] <= wd;
            `R_TRG_COUNT: count_w <= wd;
            `R_TRG_SERIAL: ser_w <= wd;
            `R_TRG_LEVEL: level_w <= wd[7:0];
            `R_TRG_HYST:  hyst_w <= wd[7:0];
            default: ;
        endcase
        // serial: a protocol and a type there are, bits of 8 clocks or more (I2C: bytes of 8 bits, both channels), no AC
        // coupling and no generator
        ser_bad <= ser_w[10:8] == 3'd0 || trg_w[3] || trg_w[12:8] != 5'd0 ||
                   (ser_w[15] ? `FH_I2C == 0 || ser_w[10:8] == 3'd7 || ser_w[12:11] != 2'd3 || mode_w[1:0] == 2'd2
                              : ser_w[10:8] > 3'd5 || t2_w[31:11] == 21'd0);
        ser_diff <= {t2_w, ser_w[15:11], trg_w[2], trg_w[0]} != {t2, ser[15:11], trg[2], ser_inv};
        total <= {1'b0, pre_w} + {1'b0, post_w};
        // repeated: within half the ring, DIV below 256; interleaved only at 250 MS/s
        rep_bad <= mode_w[6] || total > SIZE >> 1 || div_w[23:8] != 16'd0 ||
                   (mode_w[1:0] == 2'd2 && (mode_w[2] || mode_w[5] || div_w[7:0] != 8'd1));

        // averaged: a plain sample mode, within half the ring; interleaved as repeated
        avg_bad <= mode_w[2] || mode_w[8:5] != 4'd0 || total > SIZE >> 1 || al_w == 3'd0 || al_w > 3'd5 ||
                   (mode_w[1:0] == 2'd2 && div_w != 24'd1);
        pre_c  <= !mode_w[9] ? pre_w  : {1'b0, pre_w[15:1]}  + (mode_w[1:0] == 2'd0 ? 16'd4 : 16'd2);
        post_c <= !mode_w[9] ? post_w : {1'b0, post_w[15:1]} + (mode_w[1:0] == 2'd0 ? 16'd4 : 16'd2);

        cic_bad <= bad_w;

        // segments: N in its limit, the record in a slot; neither roll nor repeat
        seg_bad <= mode_w[6] || mode_w[7] || n_w < 8'd2 || n_w > n_max || total > slot_w;

        // The memory's write side
        we   <= 1'b0;
        more <= 1'b0;
        hgo  <= 1'b0;
        hgo1 <= hgo;
        hgo2 <= hgo1;
        if (more) begin
            we    <= 1'b1;
            wpos  <= {wpos[AW-1:1], 1'b1};          // a pair starts at an even address
            wdata <= second;
        end
        if (we && !ent_we) written <= written + 32'd1;
        if (roll && written[AW]) rec_wrap <= 1'b1;      // every address written; cleared as a capture writes over
        if (!(rd_busy && ra == `R_ACQ_COUNT0) || rd_end) cnt <= written;    // held only through 1E's own read
        if (ra == `R_ACQ_COUNT0 && rd_end) cnt_hi <= cnt[31:16];
        ra_ <= ha + rnd;
        rb_ <= hb + rnd;
        hw1 <= hw;
        qa  <= ra_ >>> shift;
        qb  <= rb_ >>> shift;
        hw2 <= hw1;
        if (hgo2) begin
            we     <= 1'b1;
            wpos   <= hw2;
            wdata  <= clip(qa);
            second <= clip(qb);
            more   <= pair;
        end
        if (c_we) begin
            we    <= 1'b1;
            wpos  <= cpos;
            wdata <= c_q;
            cpos  <= (cpos_next & wmask) | (cpos & ~wmask);
        end
        if (run) begin
            if (fresh && !half) held <= a;
            sa <= sum_a;
            sb <= sum_b;
            if (hires && win_end) begin
                ha  <= {sum_a[32], sum_a};
                hb  <= {sum_b[32], sum_b};
                hw  <= win;
                hgo <= !CIC;
            end
            if (!hires && (peak ? win_end : (fresh && (half || !twice)))) begin
                we    <= 1'b1;
                wpos  <= win;
                wdata <= peak ? (one ? {ahi, alo} : {blo, alo}) : twice ? {a, held} : {b, a};
                more  <= pair;
            end
            if (!hires) second <= {bhi, ahi};
            amin <= alo;
            amax <= ahi;
            bmin <= blo;
            bmax <= bhi;

            fresh <= last;
            last  <= last ? div == 24'd1 : left == 24'd1;
            left  <= last ? div - 24'd1 : left - 24'd1;
            if (last) half <= twice && !half;
            sub   <= win_end ? 25'd0 : sub + 25'd1;
            if (win_end && settle == 2'd0) win <= (win_next & wmask) | (win & ~wmask);
            if (win_end && settle != 2'd0) settle <= settle - 2'd1;
        end

        case (state)
            PREP: begin                             // the trigger's limits and the samples settle
                ser_rst <= 1'b0;
                if (!waiting) prep <= prep - 3'd1;
                twice <= hires ? !one : (one && !full) || peak;
                fresh <= 1'b1;
                half  <= 1'b0;
                last  <= div == 24'd1;
                left  <= div - 24'd1;
                sub   <= 25'd0;
                need  <= pre_n;
                settle <= settle_n;
                if (prep == 3'd0) state <= pre_n == 16'd0 && !roll && settle_n == 2'd0 ? ARMED : FILL;
            end
            FILL: if (settle != 2'd0) begin             // the filter fills: windows without a word
                if (win_end && settle == 2'd1 && pre_n == 16'd0 && !roll) state <= ARMED;
            end else if (win_end && !roll) begin
                need <= need - {14'd0, words};
                if (need == {14'd0, words}) state <= ARMED;
            end
            ARMED: begin
                wait_n   <= wait_n - 32'd1;
                auto_hit <= auto_on && wait_n == 32'd0;
                if (accept) begin
                    cfirst   <= win - back_n;
                    trg_sub  <= sub;
                    real_trg <= fire;
                    lane_b   <= fire && fire_b;
                    remain   <= dw0 ? after : post_n;
                    state    <= dw0 && after0 ? DONE : POST;
                    // the trigger's window is the delay's first; a delay of one window ends with it
                    dly      <= !dw0 && !(win_end && dw1);
                    dleft    <= win_end ? dwin - 24'd1 : dwin;
                    d1       <= win_end ? dw2 : dw1;
                end
            end
            POST: if (dly) begin
                if (win_end) begin
                    dleft <= dleft - 24'd1;
                    d1    <= dleft == 24'd2;
                    if (d1) dly <= 1'b0;
                end
            end else begin
                remain <= after;
                if (after0) state <= DONE;
            end
            default: ;
        endcase

        if (stop) repeats <= 1'b0;
        if (stop && state != DONE) {state, waiting} <= {IDLE, 1'b0};
        if (start || (again && !stop)) begin
            cont    <= !start;
            written <= 32'd0;
            {cnt, cnt_hi} <= 48'd0;
            cfirst  <= {AW{1'b0}};
            {we, more, hgo, hgo1, hgo2} <= 5'b00000;   // nothing of the last capture is written into this one
            remain  <= start ? post_c : post_n;
            wait_n  <= wait_w;
            prep    <= 3'd7;
            real_trg  <= 1'b0;
            auto_hit  <= 1'b0;
            force_now <= 1'b0;
        end
        if (start) begin
            state   <= IDLE;                       // repeated: from DONE, which begin_now ends
            repeats <= mode_w[9:7] != 3'd0;
            refused <= div_w == 24'd0 || mode_w[1:0] == 2'd3 || (ser_kind && ser_bad) ||
                       (trg_w[3] && ((trg_w[6:4] != 3'd0 && trg_w[6:4] != 3'd6) || trg_w[12:8] != 5'd0)) || (mode_w[2] && mode_w[5]) ||
                       (!mode_w[6] && (total > SIZE || post_w == 16'd0 ||  // roll uses no PRE, POST and DELAY
                                       ((pair_w || mode_w[9]) && (pre_w[0] || post_w[0] || delay_w[0])))) ||
                       (mode_w[7] && rep_bad) || (CIC && cic_bad) || (mode_w[8] && seg_bad) || (mode_w[9] && avg_bad);
            {avg, a1_n, al} <= {mode_w[9], a1_w, al_w};
            tot_n  <= total[15:0];
            {auto_on, src, peak} <= {mode_w[4] && !mode_w[8], mode_w[3] && mode_w[0], mode_w[2]};
            {roll, hires} <= mode_w[6:5];
            unit    <= CIC && mode_w[5] && order_w != 2'd0 ? (win_w[24:4] == 21'd0 ? unit_k : 9'd256) :
                       mode_w[5] && unit_w[24:8] == 17'd0 ? {1'b0, unit_w[7:0]} : 9'd256;
            {settle_n, order} <= mode_w[5] ? {2{order_w & ORDERS[2:1]}} : 4'd0;
            n_split <= !mode_w[6] && !mode_w[8] && {1'b0, pre_w} + {1'b0, post_w} <= SIZE >> 1;
            n_mask  <= mode_w[8] ? smask[AW-1:0] :
                       !mode_w[6] && {1'b0, pre_w} + {1'b0, post_w} <= SIZE >> 1 ? HALF : ALL;
            {seg, ring, k, n, n_less} <= {mode_w[8], ring_w, k_w, n_w, n_w - 8'd1};
            {slot, sbase} <= {8'd0, {AW{1'b0}}};
            shift   <= shift_w;
            rnd     <= CIC || shift_w == 6'd0 ? 34'sd0 : 34'sd1 <<< (shift_w - 6'd1);
            one    <= mode_w[1:0] != 2'd0;
            ilv    <= mode_w[1:0] == 2'd2;
            full   <= mode_w[1:0] == 2'd2 && !mode_w[2] && div_w == 24'd1;
            div    <= div_w;
            pre_n  <= pre_c;
            post_n <= post_c;
            back_n <= pre_c[AW-1:0] - (mode_w[9] ? delay_w[AW:1] : delay_w[AW-1:0]);
            dwin   <= dwin_w;
            {dw0, dw1, dw2} <= {dwin_w == 24'd0, dwin_w == 24'd1, dwin_w == 24'd2};
            trg    <= ser_kind ? {9'd0, 1'b1, trg_w[2], 2'd0} : trg_w;
            level  <= ser_kind ? 8'd64 : level_w;
            hyst   <= ser_kind ? 8'd1 : hyst_w;
            ser_rst <= ser_rst || ser_diff;
            {ser_on, ser_inv, ser, ser_lev, ser_hyst} <= {ser_kind, trg_w[0], ser_w, level_w, hyst_w};
            level2 <= level2_w;
            cond   <= cond_w;
            t1     <= t1_w;
            t2     <= t2_w;
            hold   <= hold_w;
            count  <= count_w;
        end
        w_begin <= go_w;
        if (begin_now) state <= PREP;
        if (begin_now || waiting) waiting <= clash && !start && !(stop && state != DONE);
        if (go_w && avg) {show_place, show_real} <= 12'd0;                  // an average's own place
        if (go_w) begin
            wsplit <= n_split;
            wbank  <= n_bank;
            {wmask, wbase, win, wall} <= {n_mask, n_base, n_base, empties};
            cpos <= n_base;
        end
        if (gives) begin
            rec_ok <= roll;                                                 // roll shows the ring as it fills
            {rec_seg, rec_mask, rec_base, placed_show} <= {1'b0, ALL, {AW{1'b0}}, 1'b0};
            {first, rec_split, rec_bank, rec_wrap} <= {{AW{1'b0}}, 3'b000};
            {rec_one, rec_hires, rec_src, rec_peak, rec_unit} <= {one, hires, src, peak, unit};
            rec_len <= SIZE[AW:0];
        end
        ready_d <= ready;
        rec_new <= whole || gives || showing;
        if (showing) begin
            first <= show_base | (show_first & rec_mask);
            {rec_base, rec_real, placed_show} <= {show_base, show_real, 1'b1};
        end
        if (v_go) {cfirst, wbase, wbank} <= {(2 * AW + 1){1'b0}};           // the record is in the lower half
        if (whole) begin                                                    // complete: shown and read from now
            first <= wbase | (cfirst & wmask);
            {rec_seg, rec_k, rec_mask, rec_base, placed_show} <= {seg, k, wmask, wbase, avg};
            {rec_ok, rec_split, rec_bank} <= {1'b1, wsplit, wbank};
            {rec_one, rec_hires, rec_src, rec_peak, rec_unit} <= {one, hires, src, peak, unit};
            rec_len <= tot_n[AW:0];
            if (avg) rec_hires <= 1'b1;
        end
        if (avg ? v_done : whole) rec_real <= real_trg;
        // Segments: the stamp, and each one's entry in the 8 clocks after its last word; the next capture's first word is
        // 12 after it. SEG_DONE's three numbers change together between the two
        forced  <= force_now;
        trg_out <= acc1 && (real_trg || forced);
        acc1    <= accept;                  // a clock late, as now runs
        now_clr <= state == PREP && !cont;
        now     <= now_clr ? 48'd0 : now + 48'd1;
        if (acc1) stamp <= now;
        slot_end <= slot == n;
        last_one <= seg && !ring && slot == n_less;
        ent_we  <= 1'b0;
        ent_end <= ent && ent_i == 3'd7;
        if (seg && ready && !ready_d && !start) begin
            {ent, ent_we, we, ent_i} <= 6'b111001;
            wpos     <= entry[AW-1:0];
            wdata    <= {{(16 - AW){1'b0}}, cfirst & wmask};
            ent_slot <= slot;
            {slot, sbase} <= slot_end ? {8'd0, {AW{1'b0}}} : {slot + 8'd1, sbase + wmask + 1'b1};
        end else if (ent && !start) begin
            {ent_we, we} <= 2'b11;
            ent   <= ent_i != 3'd7;
            ent_i <= ent_i + 3'd1;
            wpos  <= {wpos[AW-1:3], ent_i};
            case (ent_i)
                3'd1:    wdata <= stamp[15:0];
                3'd2:    wdata <= stamp[31:16];
                3'd3:    wdata <= stamp[47:32];
                3'd4:    wdata <= trg_sub[15:0];
                3'd5:    wdata <= {rec_real, 6'd0, trg_sub[24:16]};
                3'd6:    wdata <= {7'd0, lane_b, back};
                default: wdata <= 16'd0;
            endcase
        end
        if (ent_end) begin
            {newest, segs} <= {ent_slot, segs + 32'd1};
            if (kept != n) kept <= kept + 8'd1;
        end
        if (!(rd_busy && ra == `R_SEG_DONE) || rd_end) {kept_s, newest_s, segs_s} <= {kept, newest, segs};
        if (ra == `R_SEG_DONE && rd_end) segs_rd <= segs_s;
        if ((ready && !ready_d && last_one) || (avg && v_done_d && a1_n && v_full)) repeats <= 1'b0;     // N are in
        if (v_we) begin
            {ent_we, we} <= 2'b11;              // not one of the capture's words
            {wpos, wdata} <= {v_waddr, v_wdata};
        end
        // a refused start leaves what is held, and stays refused
        if (started && refused) repeats <= 1'b0;
        if (start) {ent, ent_end} <= 2'b00;
        if (begin_now && !cont) {kept, newest, segs} <= 48'd0;
        showing <= wr && wa == `R_SEG_SHOW && rec_seg && !ent && !ent_end && !start && !started && !waiting &&
                   (state == IDLE || (state == DONE && ready_d && !repeats));
        show_base <= show_at[AW-1:0];

        placed_d <= t_ok;
        if (avg ? whole : t_ok && !placed_d) records <= records + 16'd1;

        case (ra)
            `R_ACQ_MODE:   rd <= {6'd0, mode_w};
            `R_AVG_SHIFT:  rd <= {7'd0, a1_w, 5'd0, al_w};
            `R_AVG_COUNT:  rd <= v_count;
            `R_SEG_SETUP:  rd <= {4'd0, ring_w, k_w, n_w};
            `R_SEG_DONE:   rd <= {newest_s, kept_s};
            `R_SEG_COUNT0: rd <= segs_rd[15:0];
            `R_SEG_COUNT1: rd <= segs_rd[31:16];
            `R_ACQ_RECORDS: rd <= records;
            `R_ACQ_PLACE:  rd <= {rec_real, 4'd0, rec_place};
            `R_ACQ_SHIFT:  rd <= {6'd0, order_w, 2'd0, shift_w};
            `R_ACQ_COUNT0: rd <= cnt[15:0];
            `R_ACQ_COUNT1: rd <= cnt_hi;
            `R_ACQ_DIV0:   rd <= div_w[15:0];
            `R_ACQ_DIV1:   rd <= {8'd0, div_w[23:16]};
            `R_ACQ_PRE:    rd <= pre_w;
            `R_ACQ_POST:   rd <= post_w;
            `R_ACQ_DELAY0: rd <= delay_w[15:0];
            `R_ACQ_DELAY1: rd <= {8'd0, delay_w[23:16]};
            `R_ACQ_WAIT0:  rd <= wait_w[15:0];
            `R_ACQ_WAIT1:  rd <= wait_w[31:16];
            `R_ACQ_STATUS: rd <= {10'd0, refused, real_trg,
                                  ready && (!avg || (ready_d && !walking && !repeats)), state};
            `R_ACQ_FRAC:   rd <= {7'd0, lane_b, back};
            `R_ACQ_SUB0:   rd <= trg_sub[15:0];
            `R_ACQ_SUB1:   rd <= {7'd0, trg_sub[24:16]};
            `R_TRG_MODE:   rd <= {3'd0, trg_w};
            `R_TRG_GEN_DELAY: rd <= {10'd0, cyc_at};
            `R_TRG_LEVEL2: rd <= {{8{level2_w[7]}}, level2_w};
            `R_TRG_COND:   rd <= {14'd0, cond_w};
            `R_TRG_T1_0:   rd <= t1_w[15:0];
            `R_TRG_T1_1:   rd <= t1_w[31:16];
            `R_TRG_T2_0:   rd <= t2_w[15:0];
            `R_TRG_T2_1:   rd <= t2_w[31:16];
            `R_TRG_HOLD0:  rd <= hold_w[15:0];
            `R_TRG_HOLD1:  rd <= hold_w[31:16];
            `R_TRG_COUNT:  rd <= count_w;
            `R_TRG_SERIAL: rd <= ser_w;
            `R_TRG_LEVEL:  rd <= {{8{level_w[7]}}, level_w};
            `R_TRG_HYST:   rd <= {8'd0, hyst_w};
            default:       rd <= 16'd0;
        endcase

        if (rst) begin
            state  <= IDLE;
            {ser_w, ser_on, ser_rst} <= 18'd0;
            waiting <= 1'b0;
            mode_w <= 10'd0;
            {a1_w, al_w, avg, walking, v_go, v_done_d} <= 8'd0;
            {ring_w, k_w, n_w, ring, seg, rec_seg} <= 15'd0;
            {kept, newest, segs, kept_s, newest_s, segs_s, segs_rd} <= 128'd0;
            {ent, ent_we, ent_end, showing, placed_show} <= 5'd0;
            {repeats, again, cont, rec_real, placed_d, records} <= 21'd0;
            {order_w, shift_w} <= 8'd0;
            written <= 32'd0;
            cnt     <= 32'd0;
            cnt_hi  <= 16'd0;
            hgo   <= 1'b0;
            hgo1  <= 1'b0;
            hgo2  <= 1'b0;
            div_w  <= 24'd1;
            pre_w  <= 16'd0;
            post_w <= SIZE[15:0];
            delay_w <= 24'd0;
            dly    <= 1'b0;
            wait_w <= 32'd2500000;          // 20 ms
            trg_w  <= 13'd0;
            level2_w <= 8'd0;
            cond_w <= 2'd0;
            t1_w   <= 32'd0;
            t2_w   <= 32'd0;
            hold_w <= 32'd0;
            count_w <= 16'd1;
            level_w <= 8'd0;
            hyst_w  <= 8'd12;               // stock's
            refused   <= 1'b0;
            real_trg  <= 1'b0;
            lane_b    <= 1'b0;
            trg_sub   <= 25'd0;
            force_now <= 1'b0;
            start <= 1'b0;
            stop  <= 1'b0;
            we    <= 1'b0;
            more  <= 1'b0;
            {first, cfirst, rec_ok, rec_wrap} <= {{(2 * AW){1'b0}}, 2'b00};
            prep  <= 3'd7;
            fresh <= 1'b1;
        end
    end
endmodule
