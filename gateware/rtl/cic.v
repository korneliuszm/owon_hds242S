// High resolution by a CIC filter of order 1 (a plain sum) to 3: K running sums that wrap and never clear, then K differences
// between windows. High halves work a clock behind the low ones, to split the carries. docs/gateware-cic.md
module cic #(parameter W = 48, parameter [2:0] ORDERS = 3'b111) (    // ORDERS: bit K - 1, order K is built
    input                    clk,
    input                    kill,      // what is under way doesn't come out
    input signed      [8:0]  a,         // a sample a clock, always
    input signed      [7:0]  b,
    input                    strobe,    // a window's last sample, or the last before the first window
    input                    take,      // with it: the value is wanted, not only its history
    input                    two,       // B's values too, each after A's: 2 K clocks a window at least
    input             [2:1]  order,     // bit 1: order 2, bit 2: order 3, none: 1; one that is built, still during a capture
    input             [5:0]  shift,     // the value is rounded half up, shifted right and clipped to 16 bits
    output reg               we,
    output reg        [15:0] q,
    output reg               busy       // a value is under way, or in q
);
    localparam H = W / 2;
    wire o3 = order[2], o2 = order[1];

    // The running sums; B's run a clock behind A's, so its values take their turn without being held
    reg signed [7:0]  b1;
    wire [4*H-1:0]    s;                // the sums the differences take, B's and A's, each {high half, low half}
    wire [2*H-1:0]    s1 = s[2*H-1:0], s2 = s[4*H-1:2*H];
    genvar            c;
    generate for (c = 0; c < 2; c = c + 1) begin : ch
        wire [H-1:0]  x = c == 0 ? {{(H - 9){a[8]}}, a} : {{(H - 8){b1[7]}}, b1};
        reg           xs, c1;
        reg  [H-1:0]  l1, h1;
        wire [H:0]    n1 = {1'b0, l1} + {1'b0, x};
        initial {xs, c1, l1, h1} = {(2 * H + 2){1'b0}};
        always @(posedge clk) begin
            {c1, l1} <= n1;
            xs <= x[H-1];
        end
        wire [H:0]    m1 = {h1, 1'b1} + {{H{xs}}, c1};
        always @(posedge clk) h1 <= m1[H:1];
        wire [H-1:0]  l2, h2, l3, h3;
        if (ORDERS[2:1] != 2'd0) begin : second
            reg          c2;
            reg  [H-1:0] l, h;
            wire [H:0]   m = {h, 1'b1} + {h1, c2};
            initial {c2, l, h} = {(2 * H + 1){1'b0}};
            always @(posedge clk) begin
                {c2, l} <= {1'b0, l} + {1'b0, l1};
                h <= m[H:1];
            end
            assign {l2, h2} = {l, h};
            wire unused_m = &{1'b0, m[0]};
        end else begin : no_second
            assign {l2, h2} = {(2 * H){1'b0}};
        end
        if (ORDERS[2]) begin : third
            reg          c3;
            reg  [H-1:0] l, h;
            wire [H:0]   m = {h, 1'b1} + {h2, c3};
            initial {c3, l, h} = {(2 * H + 1){1'b0}};
            always @(posedge clk) begin
                {c3, l} <= {1'b0, l} + {1'b0, l2};
                h <= m[H:1];
            end
            assign {l3, h3} = {l, h};
            wire unused_m = &{1'b0, m[0]};
        end else begin : no_third
            assign {l3, h3} = {(2 * H){1'b0}};
        end
        assign s[c*2*H +: 2*H] = {o3 ? h3 : o2 ? h2 : h1, o3 ? l3 : o2 ? l2 : l1};
        wire unused = &{1'b0, m1[0]};
    end endgenerate

    // The differences, one subtraction a clock for all: A's first at slot 0, B's at 1, A's second at 2 ... a value's
    // next difference is due 2 clocks on, so windows of 3 clocks (order 2) or 5 (order 3) may overlap with one channel
    reg  [2:0] st, tk;                  // the strobe, until order K's sum holds its window
    wire       go = o3 ? st[2] : o2 ? st[1] : st[0], want = o3 ? tk[2] : o2 ? tk[1] : tk[0];
    reg  [5:1] slot, keep;
    wire [5:0] act = {{2{o3}}, {2{o3 || o2}}, 2'b11} & {two, 1'b1, two, 1'b1, two, 1'b1} & {slot, go};
    wire [5:0] end_ = {{2{o3}}, {2{o2}}, {2{!o3 && !o2}}};
    reg        v0, v1, on_a, on_b, e0, e1, e2;
    reg  [2:0] at0, at1;                // the difference's number, and the channel
    reg  [H-1:0] xl, xh, dl, dh, dl1;
    reg          borrow;
    reg  [H-1:0] zl [0:7];              // the last window's, in LUT memory
    reg  [H-1:0] zh [0:7];
    wire [H:0]   low  = {1'b0, xl} - {1'b0, zl[at0]};
    wire [H:0]   high = {xh, 1'b1} + {~zh[at1], !borrow};
    wire         unused = &{1'b0, high[0]};
    integer      i;
    initial begin
        {b1, st, tk, slot, keep, v0, v1, on_a, on_b, e0, e1, e2, at0, at1, borrow} = 38'd0;
        {xl, xh, dl, dh, dl1} = {(5 * H){1'b0}};
        for (i = 0; i < 8; i = i + 1) {zl[i], zh[i]} = {(2 * H){1'b0}};
    end
    always @(posedge clk) begin
        b1 <= b;
        {st, tk} <= {st[1:0], strobe, tk[1:0], take};
        slot <= {slot[4:1], go};
        keep <= {keep[4:1], want};
        v0  <= |act;
        e0  <= |(act & end_ & {keep, want});
        at0 <= {act[4] || act[5], act[2] || act[3], act[1] || act[3] || act[5]};
        xl  <= act[0] ? s1[H-1:0] : act[1] ? s2[H-1:0] : dl;
        if (v0) zl[at0] <= xl;
        {borrow, dl} <= low;
        // The high halves, a clock later
        {on_b, on_a} <= act[1:0];
        {v1, at1, e1} <= {v0, at0, e0};
        xh  <= on_a ? s1[2*H-1:H] : on_b ? s2[2*H-1:H] : dh;
        if (v1) zh[at1] <= xh;
        dh  <= high[H:1];
        dl1 <= dl;
        e2  <= e1;
        if (kill) {st, tk, slot, keep, e0, e1, e2} <= 19'd0;
    end

    // Twice the value, shifted: its last bit rounds. What leaves at the top must be the sign, else it is clipped
    wire signed [W:0] twice = {dh, dl1, 1'b0};
    wire signed [W:0] w1 = shift[5] ? (shift[4] ? twice >>> (W < 48 ? W : 48) : twice >>> 32) : shift[4] ? twice >>> 16 : twice;
    reg  [31:0] y1;
    reg  [19:0] y2;
    reg  [16:0] y3;
    reg         n1, n2, n3, o1, o2_, o3_, f1, f2, f3;       // the sign, too large, valid
    wire [31:0] w2 = shift[3] ? (shift[2] ? {{12{n1}}, y1[31:12]} : {{8{n1}}, y1[31:8]}) :
                     shift[2] ? {{4{n1}}, y1[31:4]} : y1;
    wire [19:0] w3 = shift[1] ? (shift[0] ? {{3{n2}}, y2[19:3]} : {{2{n2}}, y2[19:2]}) :
                     shift[0] ? {n2, y2[19:1]} : y2;
    initial {y1, y2, y3, n1, n2, n3, o1, o2_, o3_, f1, f2, f3, we, q} = 95'd0;
    always @(posedge clk) begin
        y1  <= w1[31:0];
        n1  <= twice[W];
        o1  <= w1[W:32] != {(W - 31){twice[W]}};
        y2  <= w2[19:0];
        n2  <= n1;
        o2_ <= o1 || w2[31:20] != {12{n1}};
        y3  <= w3[16:0];
        n3  <= n2;
        o3_ <= o2_ || w3[19:16] != {4{n2}};
        q   <= o3_ || (y3 == 17'h0FFFF) ? {n3, {15{!n3}}} : y3[16:1] + {15'd0, y3[0]};
        {f1, f2, f3, we} <= kill ? 4'd0 : {e2, f1, f2, f3};
    end
    // Every bit of st & tk, slot & keep, e0 to e2, f1 to f3 and we, looked up a clock ahead: acquire.v's end hangs on it
    initial busy = 1'b0;
    always @(posedge clk)
        busy <= !kill && |{{st[1:0], strobe} & {tk[1:0], take}, {slot[4:1], go} & {keep[4:1], want},
                           act & end_ & {keep, want}, e0, e1, e2, f1, f2, f3};
endmodule
