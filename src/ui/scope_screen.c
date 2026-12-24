#include "scope_screen.h"

#include "../hot.h"

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int64_t clamp64(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }

// Channel ground marker in the left margin: numbered tab, tip touching the grid; never below BOTTOM (the keys)
static void ground_marker(int ch, int pos, int bottom) {
    int y = clamp(UI_SCOPE_CY - pos, UI_GRID_Y + 5, bottom - 6);
    uint8_t c = ui_channel_colour(ch);
    char tag[2] = {(char)('0' + ch), 0};
    gfx_fill(0, y - 5, 8, 11, c);
    gfx_text(1, y - 5, tag, &font_small, UI_BLACK);
    gfx_vline(8, y - 3, 7, c);
    gfx_vline(9, y - 1, 3, c);
}

// The top bar's record map, as OpenOSC's: the whole record outlined, the screen's window in grey (2 px at least,
// kept inside), the trigger a T in its source's colour whose head rises above the strip
int ui_scope_map_x(void) {  // left of the battery at "100%" and all three pills (6 px padding, 3 px apart: ui_status_bar)
    int r = GFX_W - 2 - 17 - 3 - gfx_text_width("100%", &font_small) - 6;
    static const char *const marks[] = {UI_GEN_MARK, UI_USB_MARK, UI_BLE_MARK};
    for (int i = 0; i < 3; i++) r -= gfx_text_width(marks[i], &font_small) + 6 + 3;
    return r - UI_SCOPE_MAP_W;
}

static void record_map(const ui_scope_view_t *v) {
    enum { Y = 5, H = 9, IN = UI_SCOPE_MAP_W - 2 };
    const int X = ui_scope_map_x();
    gfx_rect(X, Y, UI_SCOPE_MAP_W, H, UI_FRAME);
    gfx_fill(X + 1, Y + 1, IN, H - 2, UI_PANEL);
    int64_t len = v->map_len, a = v->map_start, b = a + (v->map_span > 0 ? v->map_span : 1);
    int left = (int)(clamp64(a, 0, len) * IN / len);
    int right = (int)((clamp64(b, 0, len) * IN + len - 1) / len);
    int w = clamp(right - left, 2, IN);
    left = clamp(left, 0, IN - w);
    gfx_fill(X + 1 + left, Y + 1, w, H - 2, UI_MUTED);
    if (v->map_trig >= 0) {
        int t = clamp((int)((int64_t)v->map_trig * IN / len), 0, IN - 1);
        uint8_t tc = ui_channel_colour(v->trig_ch);
        gfx_vline(X + 1 + t, Y + 1, H - 2, tc);
        gfx_fill(X + t, Y - 2, 3, 2, tc);
    }
}

static bool (*ref_read)(unsigned n, unsigned off, int8_t *buf, unsigned len);
void ui_scope_ref_reader(bool (*read)(unsigned n, unsigned off, int8_t *buf, unsigned len)) { ref_read = read; }

// A reference's count as drawn: scaled about its position at the save (Follow), counts above the centre
static int ref_y(const ui_scope_view_t *v, unsigned n, int c) {
    float y = (float)v->ref_to[n] + (float)(c - v->ref_from[n]) * v->ref_gain[n];
    return UI_SCOPE_CY - (int)(y < -1000.0f ? -1000.0f : y > 1000.0f ? 1000.0f : y + (y < 0 ? -0.5f : 0.5f));
}

// Each column joined to the one before. Read a chunk at a time: the points are not kept in RAM. Scaled, a column that
// was off the screen at the save (the readout clipped it) is left out.
bool ui_scope_ref_line(const ui_scope_view_t *v, unsigned n, void (*col_fn)(void *user, int c, int y0, int y1),
                       void *user, int *mid) {
    int8_t b[60];
    bool scaled = v->ref_gain[n] != 1.0f || v->ref_from[n] != v->ref_to[n], joined = false;
    int col = 0, top = 0, bot = 0;
    unsigned off = 0;
    for (; ref_read && off < UI_REF_POINTS && ref_read(n, off, b, sizeof b); off += sizeof b) {
        for (unsigned j = 0; j < sizeof b; j += 2, col++) {
            int hi = b[j] > b[j + 1] ? b[j] : b[j + 1], lo = b[j] + b[j + 1] - hi;
            if (scaled && (hi >= 127 || lo <= -128)) {
                joined = false;
                continue;
            }
            int y0 = ref_y(v, n, hi), y1 = ref_y(v, n, lo), d0 = y0, d1 = y1;
            if (joined && d0 > bot) d0 = bot;  // below the last column: reach up to it
            if (joined && d1 < top) d1 = top;
            col_fn(user, col, d0, d1);
            top = y0, bot = y1, joined = true;
        }
    }
    *mid = col && joined ? (top + bot) / 2 : UI_REF_NO_TAG;
    return off >= UI_REF_POINTS;
}

static void ref_vline(void *user, int c, int y0, int y1) {
    (void)user;
    gfx_vline(UI_TRACE_X0 + c, y0, y1 - y0 + 1, UI_VIOLET);
}

// The shown references in violet, under everything but the FPGA's traces; "Rn" at the right end. A line our
// gateware draws below the frame (ref_below) gets only its tag here.
static void references(const ui_scope_view_t *v) {
    gfx_rect_t was = gfx_clip_get();
    gfx_clip(UI_GRID_X + 1, UI_GRID_Y + 1, UI_GRID_W - 2, UI_GRID_H - 2);
    for (unsigned n = 0; n < UI_SCOPE_REFS; n++) {
        if (!(v->refs >> n & 1U)) continue;
        int mid = v->ref_tag_y[n];
        if (!(v->ref_below >> n & 1U)) {
            if (!ref_read) continue;
            ui_scope_ref_line(v, n, ref_vline, NULL, &mid);
        }
        if (mid != UI_REF_NO_TAG) {
            char tag[3] = {'R', (char)('1' + n), 0};
            int y = clamp(mid - 5, UI_GRID_Y + 2, UI_GRID_Y + UI_GRID_H - 12);
            gfx_text(UI_GRID_X + UI_GRID_W - 15, y, tag, &font_small, UI_VIOLET);
        }
    }
    gfx_clip_set(was);
}

// Trigger level marker in the right margin, in the source's colour, tip touching the grid; the second level's hollow
static void level_marker(int ch, int counts, int bottom, bool second) {
    int y = clamp(UI_SCOPE_CY - counts, UI_GRID_Y + 5, bottom - 6);
    uint8_t c = ui_channel_colour(ch);
    int x = UI_GRID_X + UI_GRID_W;
    gfx_vline(x, y - 1, 3, c);
    gfx_vline(x + 1, y - 3, 7, c);
    if (second) gfx_rect(x + 2, y - 5, GFX_W - x - 2, 11, c);
    else gfx_fill(x + 2, y - 5, GFX_W - x - 2, 11, c);
    gfx_text(x + 2, y - 5, "T", &font_small, second ? c : UI_BLACK);
}

static uint8_t trig_colour(const ui_scope_view_t *v) { return v->trig_gen ? UI_ACCENT : ui_channel_colour(v->trig_ch); }

static void markers(const ui_scope_view_t *v) {
    int bottom = v->cards ? UI_KEYS_Y : UI_FOOT_Y;  // above the keys
    for (int i = 1; i >= 0; i--) {  // CH1 drawn last, on top
        if (v->ch[i].on) ground_marker(i + 1, v->ch[i].pos, bottom);
    }
    if (v->trig_gen) return;
    if (v->trig_two) level_marker(v->trig_ch, v->trig_y2, bottom, true);
    level_marker(v->trig_ch, v->trig_y, bottom, false);  // over the second where they meet
}

// The top bar's glyphs of the trigger kinds after Edge (scope.h's order), 9 x 11 as its: rows from the top, bit 8 the
// left column. A pulse, a runt under its dotted upper level, a step into a dotted band, a slope, a level held past a
// tick, two edges and the Nth; then the window's exit, a runt of either polarity and a serial line over its bits' ticks.
// The other polarity is drawn upside down.
static const uint16_t kind_glyphs[9][11] = {
    {0x07C, 0x044, 0x044, 0x044, 0x044, 0x044, 0x044, 0x044, 0x044, 0x044, 0x1C7},
    {0x155, 0x000, 0x000, 0x000, 0x000, 0x07C, 0x044, 0x044, 0x044, 0x044, 0x1C7},
    {0x000, 0x000, 0x155, 0x000, 0x000, 0x03F, 0x020, 0x020, 0x175, 0x020, 0x1E0},
    {0x003, 0x004, 0x004, 0x008, 0x008, 0x010, 0x020, 0x020, 0x040, 0x040, 0x180},
    {0x07E, 0x040, 0x041, 0x041, 0x041, 0x040, 0x040, 0x040, 0x040, 0x040, 0x1C0},
    {0x007, 0x004, 0x004, 0x004, 0x004, 0x0A4, 0x0A4, 0x0A4, 0x0A4, 0x0A4, 0x1FC},
    {0x000, 0x000, 0x155, 0x000, 0x000, 0x1F8, 0x008, 0x008, 0x15D, 0x008, 0x00F},
    {0x155, 0x000, 0x0F0, 0x090, 0x090, 0x193, 0x012, 0x012, 0x01E, 0x000, 0x155},
    {0x1BD, 0x0A5, 0x0A5, 0x0A5, 0x0A5, 0x0A5, 0x0A5, 0x0E7, 0x000, 0x000, 0x155},
};

static int kind_icon(int x, int y, unsigned kind, unsigned edge, uint8_t c) {
    if (kind == 0 || kind > 7) return ui_edge_icon(x, y, edge, c);
    bool exit = edge == 1 && kind == 3, serial = kind == 7, flip = edge == 1 && !exit && !serial;
    const uint16_t *g = kind_glyphs[serial ? 8 : exit ? 6 : kind == 2 && edge == 2 ? 7 : kind - 1];
    for (int r = 0; r < 11; r++) {
        for (int i = 0; i < 9; i++) {
            if (g[flip ? 10 - r : r] >> (8 - i) & 1U) gfx_pixel(x + i, y + r, c);
        }
    }
    return x + 9;
}

// Trigger point: a small triangle on the grid's top edge, pointing down. Past the edge (the horizontal
// position moved it off the screen) a triangle pointing out of the screen sits at that edge instead.
static void position_marker(int dx, uint8_t c) {  // in the trigger source's colour, as its level and top-bar summary
    int lo = UI_GRID_X + 4, hi = UI_GRID_X + UI_GRID_W - 5, x = UI_SCOPE_CX + dx;
    if (x >= lo && x <= hi) {
        for (int i = 0; i < 5; i++) {
            gfx_hline(x - (4 - i), UI_GRID_Y + i, 2 * (4 - i) + 1, c);
        }
        return;
    }
    bool left = x < lo;
    for (int i = 0; i < 5; i++) {  // apex at the edge, 9 rows tall at the base
        gfx_vline(left ? UI_GRID_X + i : UI_GRID_X + UI_GRID_W - 1 - i, UI_GRID_Y + 4 - i, 2 * i + 1, c);
    }
}

#define DEC_TAG_X (UI_GRID_X + 2)
#define DEC_TAG_GAP 3
int ui_scope_dec_first(const char *tag) { return DEC_TAG_X + gfx_text_width(tag, &font_small) + 6 + DEC_TAG_GAP - UI_TRACE_X0; }

// One row of frames along the grid's bottom: a box per frame, its value inside when it fits; the tag at left. A frame
// that starts under the tag is drawn from the tag's edge on, its box open there: it began earlier.
static void decode_strip(const ui_scope_view_t *v, int y) {
    int h = 13;
    int tx = ui_tag(DEC_TAG_X, y + 1, 11, v->decode, &font_small, v->dec_colour, UI_BLACK) + DEC_TAG_GAP;
    for (int i = 0; i < v->nlabels; i++) {
        const ui_dec_label_t *l = &v->labels[i];
        int x0 = UI_TRACE_X0 + l->x0, x1 = UI_TRACE_X0 + l->x1;
        bool cut = x0 < tx;
        if (cut) x0 = tx;
        uint8_t c = l->error ? UI_RED : v->dec_colour;
        int w = x1 - x0 + 1;
        if (w < 3) {  // a narrow frame's mark stands at its start: none for the last 2 px of one under the tag
            if (!cut) gfx_vline(x0, y + 2, h - 4, c);
            continue;
        }
        gfx_fill(x0, y, w, h, UI_PANEL);
        gfx_rect(x0, y, w, h, c);
        if (cut) gfx_vline(x0, y + 1, h - 2, UI_PANEL);
        if (gfx_text_width(l->text, &font_small) + 2 <= w) {
            gfx_text_box(x0, y + 1, w, h - 2, l->text, &font_small, l->error ? UI_RED : UI_TEXT, GFX_CENTRE);
        }
    }
}

// The table view: over the whole grid (the traces hidden), a header with the tag and the rows shown, then a row a frame
static void decode_table(const ui_scope_view_t *v) {
    const int x = UI_GRID_X, y = UI_GRID_Y, w = UI_GRID_W, pitch = 11;
    gfx_fill(x, y, w, UI_GRID_H, UI_BG);
    if (!gfx_rows_visible(y, UI_GRID_H)) return;
    const int fh = font_small.height;  // the tag and the header as tall as the font, as the top bar's pills
    ui_tag(x + 2, y + 2, fh, v->decode, &font_small, v->dec_colour, UI_BLACK);
    gfx_text_box(x, y + 2, w - 4, fh, v->dec_count, &font_small, UI_MUTED, GFX_RIGHT);
    int ty = y + fh + 4;
    char tt[12] = "Time ";
    const char *u = v->dec_unit ? v->dec_unit : "";
    for (int i = 0; u[i] && i < 2; i++) tt[5 + i] = u[i] == 'u' ? UI_MICRO[0] : u[i];
    gfx_text_box(x, ty, 34, font_small.height, "#", &font_small, UI_MUTED, GFX_RIGHT);
    gfx_text_box(x, ty, 112, font_small.height, v->dec_from_start ? "From start" : tt, &font_small, UI_MUTED, GFX_RIGHT);
    gfx_text(x + UI_DEC_DATA_X, ty, "Data", &font_small, UI_MUTED);
    if (v->dec_rows[0].ascii || !v->dec_nrows) gfx_text(x + UI_DEC_CHAR_X, ty, "Char", &font_small, UI_MUTED);
    gfx_hline(x + 2, ty + fh, w - 4, UI_FRAME);
    for (int i = 0; i < v->dec_nrows && i < UI_DEC_ROWS; i++) {
        const ui_dec_row_t *r = &v->dec_rows[i];
        int ry = ty + fh + 2 + i * pitch;
        if (!gfx_rows_visible(ry, pitch)) continue;
        uint8_t c = r->error ? UI_RED : UI_TEXT;
        gfx_text_box(x, ry, 34, pitch, r->num, &font_small, UI_MUTED, GFX_RIGHT);
        gfx_text_box(x, ry, 112, pitch, r->time, &font_small, c, GFX_RIGHT);
        gfx_text(x + UI_DEC_DATA_X, ry, r->data, &font_small, c);
        if (r->ascii) {
            char a[2] = {r->ascii, 0};
            gfx_text(x + UI_DEC_CHAR_X + 12, ry, a, &font_small, c);
        }
    }
}

static void vdots(int x, int y, int h, int step, uint8_t c) {
    for (int i = 0; i < h; i += step) gfx_pixel(x, y + i, c);
}

#ifdef BOARD_HDS242S_V12
// The FFT view: the grid replaced by a plot of 7 divisions between a readout row and a frequency axis. Entries (the V12
// FPGA's run budget) stay low: horizontal lines only, the curve joined column to column, filled below it unless lean.
static void fft_plot(const ui_fft_t *f) {
    const int x = UI_GRID_X, w = UI_GRID_W, y = UI_GRID_Y, px = x + 1, py = y + 13, fh = font_small.height;
    gfx_fill(x, y, w, UI_GRID_H, UI_BG);
    if (!gfx_rows_visible(y, UI_GRID_H)) return;
    uint8_t col = ui_channel_colour(f->ch);
    char tag[8] = {'C', 'H', (char)('0' + f->ch), 0};
    int tx = ui_tag(x + 2, y + 1, fh, tag, &font_small, col, UI_BLACK) + 4;
    gfx_text(tx, y + 1, f->tag, &font_small, UI_MUTED);
    gfx_text_box(x, y + 1, w - 3, fh, f->marker, &font_small, f->manual ? UI_PINK : UI_TEXT, GFX_RIGHT);
    for (int i = 0; i <= 7; i++) gfx_hline(px, py + i * 25, UI_FFT_COLS, UI_FRAME);
    static const int ax[5] = {0, 75, 150, 225, 300};  // the frequency axis on the plot's foot, over a backing (the cards cover the rows below)
    int lh = fh + 1, ly = py + UI_FFT_H - lh - 1;
    if (f->state != 1) {
        static const char *const msg[] = {"Reading...", "", "Timebase too slow", "Channel is off", "Read failed"};
        const char *m = msg[f->state < 5 ? f->state : 4];
        gfx_text_box(px, py, UI_FFT_COLS, UI_FFT_H, m, &font_small, UI_TEXT, GFX_CENTRE);
        return;
    }
    gfx_text(px + 3, py + 2, f->top, &font_small, UI_MUTED);
    gfx_text_box(px, py + 2, UI_FFT_COLS - 3, fh, f->step, &font_small, UI_MUTED, GFX_RIGHT);
    if (f->cur < UI_FFT_COLS) {
        // dotted, drawn first so the spectrum stays on top; lean frames keep only the marker's stem
        for (int y = 0; y < (gfx_lean ? 8 : UI_FFT_H); y += 3) gfx_pixel(px + f->cur, py + y, UI_PINK);
        gfx_fill(px + f->cur - 2, py, 5, 2, UI_PINK);
    }
    int prev = -1, foot = py + UI_FFT_H;
    for (int c = 0; c < UI_FFT_COLS; c++) {
        int h = f->h[c] ? f->h[c] : 1;  // below the floor: the line runs along the foot
        int top = py + UI_FFT_H - h, lo = top, hi = top;
        if (prev >= 0 && prev < top) lo = prev + 1 < top ? prev + 1 : top;  // the line reaches the column before
        if (prev > top) hi = prev - 1;
        if (gfx_lean) {
            gfx_pixel(px + c, top, col);
        } else {
            gfx_vline(px + c, lo, hi - lo + 1, col);
            if (hi + 1 < foot) gfx_vline(px + c, hi + 1, foot - hi - 1, UI_PANEL);
        }
        prev = top;
    }
    for (int i = 0; i < 5; i++) {
        int lw = gfx_text_width(f->axis[i], &font_small), lx = px + ax[i] - lw / 2;
        lx = lx < px ? px : lx + lw > px + UI_FFT_COLS ? px + UI_FFT_COLS - lw : lx;
        gfx_fill(lx - 1, ly, lw + 2, lh, UI_BG);
        gfx_text(lx, ly, f->axis[i], &font_small, UI_MUTED);
    }
}

static void xy_plot(const ui_xy_t *p) {
    const int x = UI_GRID_X, y = UI_GRID_Y, px = x + 1, py = y + 1, fh = font_small.height;
    gfx_fill(x, y, UI_GRID_W, UI_GRID_H, UI_BG);
    if (!gfx_rows_visible(y, UI_GRID_H)) return;
    for (int gy = 0; gy <= UI_XY_H; gy += 25) {  // dots at the divisions, the axes denser
        for (int gx = 0; gx <= UI_XY_W; gx += 25) gfx_pixel(x + gx + (gx < UI_XY_W), y + gy + (gy < UI_XY_H), UI_FRAME);
    }
    gfx_hdots(px, y + UI_XY_H / 2 + 1, UI_XY_W, 5, UI_FRAME);
    vdots(x + UI_XY_W / 2 + 1, py, UI_XY_H, 5, UI_FRAME);
    if (p->state == 1 && p->bits) {
        uint8_t c = p->tester ? UI_CH2 : UI_ACCENT;
        for (int r = 0; r < UI_XY_H; r++) {
            if (!gfx_rows_visible(py + r, 1)) continue;
            const uint8_t *row = p->bits + r * UI_XY_STRIDE;
            for (int i = 0, from = -1; i <= UI_XY_W; i++) {
                bool lit = i < UI_XY_W && (row[i >> 3] >> (i & 7) & 1);
                if (lit && from < 0) from = i;
                else if (!lit && from >= 0) gfx_hline(px + from, py + r, i - from, c), from = -1;
            }
        }
    } else {
        static const char *const msg[] = {"Reading...", "", "Timebase too slow", "Turn both channels on", "Read failed"};
        gfx_text_box(px, py + 60, UI_XY_W, fh, msg[p->state < 5 ? p->state : 4], &font_small, UI_TEXT, GFX_CENTRE);
    }
    gfx_text(px + 3, py + 2, p->head, &font_small, UI_MUTED);
    gfx_text_box(px, py + 2, UI_XY_W - 3, fh, p->scale, &font_small, UI_MUTED, GFX_RIGHT);
    gfx_text(px + 3, py + 4 + fh, p->value, &font_small, UI_TEXT);
}
#endif


// Cursor name in a small box ("T1", "V2"): filled while the arrows move it, outlined otherwise
#define CUR_TAG_W 14
static void cursor_tag(int x, int y, char axis, int n, bool sel) {
    char t[3] = {axis, (char)('0' + n), 0};
    gfx_fill(x, y, CUR_TAG_W, 11, sel ? UI_PINK : UI_PANEL);
    gfx_rect(x, y, CUR_TAG_W, 11, UI_PINK);
    gfx_text(x + 1, y, t, &font_small, sel ? UI_BLACK : UI_PINK);
}

// From the grid's first line to its last (8 x 12 divisions of 25 px), where the FPGA draws them
#define CUR_X0 UI_GRID_X
#define CUR_Y0 UI_GRID_Y
#define CUR_W (UI_CURSOR_COLS + 1)
#define CUR_H (2 * UI_CURSOR_MAX + 1)

static int cur_px(const ui_scope_view_t *v, int i) { return CUR_X0 + clamp(v->cur_x[i], 0, UI_CURSOR_COLS); }
static int cur_py(const ui_scope_view_t *v, int i) {
    return clamp(UI_SCOPE_CY - v->cur_y[i], CUR_Y0, CUR_Y0 + CUR_H - 1);
}
// Line I of the time (VOLT 0) or voltage (1) pair is the one the arrows move
static bool cur_selected(const ui_scope_view_t *v, int volt, int i) {
    return v->cur_axis == volt && (v->cur_sel == 2 || v->cur_sel == i);
}

// Time cursors as vertical lines, voltage cursors as horizontal ones: solid when selected, else dotted
static void cursor_lines(const ui_scope_view_t *v) {
    for (int i = 0; i < 2; i++) {
        if (cur_selected(v, 0, i)) gfx_vline(cur_px(v, i), CUR_Y0, CUR_H, UI_PINK);
        else vdots(cur_px(v, i), CUR_Y0, CUR_H, 3, UI_PINK);
        if (cur_selected(v, 1, i)) gfx_hline(CUR_X0, cur_py(v, i), CUR_W, UI_PINK);
        else gfx_hdots(CUR_X0, cur_py(v, i), CUR_W, 3, UI_PINK);
    }
}

// Names drawn last: time cursors' at the top (a row lower under CAL), voltage cursors' at the left edge. Two that would
// overlap are stacked: T2 a row lower, V2 beside V1.
static void cursor_tags(const ui_scope_view_t *v) {
    int tx[2], vy[2], ty = CUR_Y0 + 6 + (v->cal_fb || v->seg[0] ? 13 : 0);
    for (int i = 0; i < 2; i++) {
        int x = cur_px(v, i), y = cur_py(v, i);
        tx[i] = x + CUR_TAG_W + 1 > CUR_X0 + CUR_W ? x - CUR_TAG_W : x + 1;
        vy[i] = y - 11 < CUR_Y0 ? y + 1 : y - 11;
    }
    bool tclash = tx[1] - tx[0] <= CUR_TAG_W && tx[0] - tx[1] <= CUR_TAG_W, vclash = vy[1] - vy[0] <= 11 && vy[0] - vy[1] <= 11;
    for (int i = 0; i < 2; i++) {
        cursor_tag(tx[i], ty + (i && tclash ? 12 : 0), 'T', i + 1, cur_selected(v, 0, i));
        cursor_tag(CUR_X0 + 1 + (i && vclash ? CUR_TAG_W + 2 : 0), vy[i], 'V', i + 1, cur_selected(v, 1, i));
    }
}

// Strips: rows along the grid's bottom, a tag then the items "Label value" in even columns, as few rows as fit them.
// A value's space before its unit is left out here ("250.0Hz"): the medium font needs no help.
#define STRIP_X0 (UI_GRID_X + 1)
#define STRIP_X1 (UI_GRID_X + UI_GRID_W - 1)
#define STRIP_GAP 8

static void unspaced(char *out, const char *v) {
    for (int i = 0; v[i] && i < 19; i++) {
        if (v[i] != ' ') *out++ = v[i];
    }
    *out = 0;
}

static int item_w(const ui_meas_t *m) {
    char t[20];
    unspaced(t, m->value);
    return gfx_text_width(m->name, &font_small) + 5 + gfx_text_width(t, &font_small);  // as strip_draw
}

static int strip_x0(const char *tag) { return STRIP_X0 + 3 + gfx_text_width(tag, &font_small) + 6 + STRIP_GAP; }

// Rows needed for N items in even columns from the tag's end to the strip's
static int strip_rows(const char *tag, const ui_meas_t *m, int n) {
    int avail = STRIP_X1 - 2 - strip_x0(tag);
    for (int rows = 1; rows < n; rows++) {
        int per = (n + rows - 1) / rows, ok = 1;
        for (int i = 0; i < n && ok; i++) ok = item_w(&m[i]) + STRIP_GAP <= avail / per;
        if (ok) return rows;
    }
    return n > 0 ? n : 1;
}

// A see-through panel: the trace shows on every other row, the text over a black halo. Whole rows, not dots: stock's
// FPGA holds 8,192 colour runs a frame, and dots took 300 a row (docs/internals.md "Run limit"). SOLID: see strip_load.
static void strip_draw(int top, int rows, const char *tag, uint8_t tag_bg, const ui_meas_t *m, int n, bool solid) {
    int h = rows * UI_STRIP_H;
    if (solid) gfx_fill(STRIP_X0, top, STRIP_X1 - STRIP_X0, h, UI_PANEL);
    else for (int y = top + 2; y < top + h; y += 2) gfx_hline(STRIP_X0, y, STRIP_X1 - STRIP_X0, UI_PANEL);
    gfx_hline(STRIP_X0, top, STRIP_X1 - STRIP_X0, UI_FRAME);
    ui_tag(STRIP_X0 + 3, top + 2, 11, tag, &font_small, tag_bg, UI_BLACK);
    int x0 = strip_x0(tag), per = (n + rows - 1) / rows, colw = (STRIP_X1 - 2 - x0) / (per ? per : 1);
    for (int i = 0; i < n; i++) {
        int x = x0 + i % per * colw, y = top + i / per * UI_STRIP_H;
        char t[20];
        unspaced(t, m[i].value);
        int lw = gfx_text_width(m[i].name, &font_small) + 5;  // font_small: halos clear of the next row
        uint8_t c = m[i].colour ? m[i].colour : UI_TEXT, halo = solid ? UI_PANEL : UI_BLACK;
        gfx_text_halo(x, y + 2, m[i].name, &font_small, UI_TEXT, halo);
        gfx_text_halo(x + lw, y + 2, t, &font_small, c, halo);
    }
}

// A strip stacked up from *BOTTOM (moved up by its rows)
static void strip(int *bottom, const char *tag, uint8_t tag_bg, const ui_meas_t *m, int n, bool solid) {
    int rows = strip_rows(tag, m, n);
    *bottom -= rows * UI_STRIP_H;
    if (gfx_rows_visible(*bottom - 1, rows * UI_STRIP_H + 2)) strip_draw(*bottom, rows, tag, tag_bg, m, n, solid);
}

// The cursors' readout: dT = T2 - T1, 1/dT, V1 and V2 from the channel's 0 V, dV = V2 - V1
static void cursor_strip(const ui_scope_view_t *v, int *bottom, bool solid) {
    char t[5][20];
    float dt = (float)(v->cur_x[1] - v->cur_x[0]) * v->cur_s_per_col;
    int pos = v->ch[v->cur_ch == 2 ? 1 : 0].pos;
    float vpc = v->cur_v_per_count, v1 = (float)(v->cur_y[0] - pos) * vpc, v2 = (float)(v->cur_y[1] - pos) * vpc;
    ui_fmt_si(t[0], dt, "s");
    const char *inv = dt != 0 ? ui_fmt_si(t[1], 1.0f / (dt < 0 ? -dt : dt), "Hz") : "----";
    ui_fmt_si(t[2], v1, "V");
    ui_fmt_si(t[3], v2, "V");
    ui_fmt_si(t[4], v2 - v1, "V");
    uint8_t c = ui_channel_colour(v->cur_ch);
    ui_meas_t m[5] = {{"dT", t[0], 0}, {"1/dT", inv, 0}, {"V1", t[2], c}, {"V2", t[3], c}, {"dV", t[4], c}};
    strip(bottom, "Cur", UI_PINK, m, 5, solid);  // V1, V2 and dV in the channel's colour
}

// The measurement strip(s): one channel's items, or CH1's row and CH2's with Source Both
static void meas_strips(const ui_scope_view_t *v, int *bottom, bool solid) {
    if (v->meas_both) {
        ui_meas_t m1[UI_SCOPE_MEAS_BOTH], m2[UI_SCOPE_MEAS_BOTH];
        int n = v->nmeas > UI_SCOPE_MEAS_BOTH ? UI_SCOPE_MEAS_BOTH : v->nmeas;
        for (int i = 0; i < n; i++) {
            m1[i] = (ui_meas_t){v->meas_name[i], v->meas_value[i], ui_channel_colour(1)};
            m2[i] = (ui_meas_t){v->meas_name[i], v->meas_value2[i], ui_channel_colour(2)};
        }
        strip(bottom, "2", ui_channel_colour(2), m2, n, solid);
        strip(bottom, "1", ui_channel_colour(1), m1, n, solid);
        return;
    }
    ui_meas_t m[UI_SCOPE_MEAS];
    int n = v->nmeas > UI_SCOPE_MEAS ? UI_SCOPE_MEAS : v->nmeas;
    for (int i = 0; i < n; i++) m[i] = (ui_meas_t){v->meas_name[i], v->meas_value[i], ui_channel_colour(v->meas_ch)};
    const char *tag = v->meas_record ? (v->meas_ch == 2 ? "2 Rec" : "1 Rec") : v->meas_ch == 2 ? "2" : "1";
    strip(bottom, tag, ui_channel_colour(v->meas_ch), m, n, solid);
}

// What the strips, decode strip and toast cost of the FPGA's 8,192 runs, in strip rows at the widest texts (up to 890
// runs each, 610 solid, over a screen of 3,300): past SOLID the strips are solid, past MOST the measurements give way
#define LOAD_SOLID 5
#define LOAD_MOST 7
static int strip_load(const ui_scope_view_t *v) {
    int meas = !v->readouts ? 0 : v->meas_both ? 2 * ((v->nmeas + 1) / 2) : (v->nmeas + 1) / 2;
    return meas + (v->cursors ? 3 : 0) + (v->decode[0] ? 2 : 0) + (v->toast[0] ? 2 : 0);
}

static void scopy(char *o, size_t n, const char *s) {
    size_t i = 0;
    for (; s[i] && i + 1 < n; i++) o[i] = s[i];
    o[i] = 0;
}

static void sjoin(char *o, size_t n, const char *a, const char *b, const char *c) {  // O may not be A, B or C
    size_t i = 0;
    for (const char *const *p = (const char *const[]){a, b, c, 0}; *p; p++) {
        for (const char *s = *p; *s && i + 1 < n; s++) o[i++] = *s;
    }
    o[i] = 0;
}

static bool fits_card(const char *v) { return gfx_text_width(v, &font_medium) <= UI_KEY_W - 6; }

char *ui_scope_level_text(char *out, int64_t uv) { return ui_fmt_si_short(out, (float)uv / 1e6f, "V"); }

void ui_scope_time_value(char *out, size_t n, const char *time) {
    scopy(out, n, time);
    for (char *p = out; *p; p++) {  // stock's "5.0ns": "5ns"
        if (p[0] == '.' && p[1] == '0' && (p[2] < '0' || p[2] > '9')) {
            for (char *q = p; (q[0] = q[2]) != 0; q++) {}  // two characters left, the terminator too
            break;
        }
    }
}

void ui_scope_input_value(char *out, size_t n, int ch, const char *coupling, const char *probe) {
    char c[4] = {'C', 'H', (char)('0' + ch), 0}, t[24];
    sjoin(t, sizeof t, coupling, " ", probe);
    sjoin(out, n, c, " ", t);
    if (!fits_card(out)) scopy(out, n, t);  // the card's colour names the channel
}

// To two digits, and from 100 m in the whole unit: "500mV" is "0.5V", "88.8mV" "89mV", "8.88ms" "8.9ms", "347us" "350us"
SLOW static void two_digits(char *s) {
    char unit[4];
    unsigned v = 0, n = 0;
    int dec = 0;  // digits after the point, below 0 zeros before it
    bool point = false;
    const char *p = s;
    for (; (*p >= '0' && *p <= '9') || *p == '.'; p++) {
        if (*p == '.') point = true;
        else v = v * 10U + (unsigned)(*p - '0'), dec += point;
    }
    scopy(unit, sizeof unit, p);
    if (v >= 995U && !dec) v = 990U;  // no carry into the next unit: "999ms" is "0.99s"
    for (; v >= 100U; dec--) v = (v + 5U) / 10U;
    bool milli = dec < 0 && unit[0] == 'm' && unit[1];
    if (milli) dec = 2;
    if (dec > 0 && v % 10U == 0) v /= 10U, dec--;
    if (milli) s[n++] = '0', s[n++] = '.';
    if (v >= 10U) s[n++] = (char)('0' + v / 10U);
    if (dec == 1 && !milli) s[n++] = '.';
    s[n++] = (char)('0' + v % 10U);
    if (dec < 0) s[n++] = '0';
    scopy(s + n, sizeof unit, milli ? unit + 1 : unit);
}

void ui_scope_scale_value(char *out, size_t n, const char *vdiv, const char *time) {
    char v[16], t[16];
    scopy(v, sizeof v, vdiv);
    ui_scope_time_value(t, sizeof t, time);
    for (int step = 0; step < 4; step++) {  // shortened only when too wide: the V/div first, then the timebase
        if (step == 1) two_digits(v);
        if (step == 2) two_digits(t);
        sjoin(out, n, v + (step == 3 && v[0] == '0'), " ", t);  // ".89V 890ns"
        if (gfx_text_width(out, &font_small) <= UI_KEY_W - 6) return;
    }
}

void ui_scope_draw(const ui_scope_view_t *v, const ui_menu_t *menu) {
    gfx_clip_reset();
    gfx_clear(UI_BG);
    gfx_fill(UI_GRID_X, UI_GRID_Y, UI_GRID_W, UI_GRID_H, UI_CLEAR);  // the FPGA's graticule and traces

    // The top bar, as OpenOSC's: state, the trigger (edge, source, level), links and battery; each channel's scale,
    // coupling and probe are on the F1 and F2 cards (owner, 2026-12-05)
    ui_status_t s = {
        .running = v->running, .state = v->state, .battery = v->battery, .battery_low = v->battery_low,
        .battery_charging = v->battery_charging, .usb = v->usb, .gen = v->gen, .ble = v->ble,
    };
    // The sample rate and the record map left of the pills' reserved room: they never move as the pills come and go
    int mx = ui_scope_map_x(), rate_x = mx - 3 - (v->rate[0] ? gfx_text_width(v->rate, &font_small) : 0);
    ui_status_bar(&s);
    int icons = rate_x - 1;  // the widest level beside the widest rate; the others stay further apart
    if (v->rate[0]) gfx_text(rate_x, ui_readout_y(0), v->rate, &font_small, UI_TEXT);
    if (v->map_len) record_map(v);
    int x = UI_SCOPE_READOUT_X;  // test_readout_fit: the widest level fits
    if (v->trig_level[0] && x < icons) {  // the edge, the source's tag and the level in its colour
        gfx_rect_t was = gfx_clip_get();
        gfx_clip(x, 0, icons - x, UI_STATUS_H - 1);
        int ty = ui_readout_y(0);  // the pills' row
        uint8_t tc = trig_colour(v);
        char tag[2] = {v->trig_gen ? 'G' : (char)('0' + v->trig_ch), 0};
        x = kind_icon(x, 4, v->trig_kind, v->trig_edge, tc) + 3;
        x = ui_tag(x, 1, 17, tag, &font_small, tc, UI_BLACK) + 3;
        gfx_text(x, ty, v->trig_level, &font_small, tc);
        gfx_clip_set(was);
    }
    bool fft_on = false;
#ifdef BOARD_HDS242S_V12
    fft_on = v->fft.on || v->xy.on;  // either takes the grid
#endif
    if (v->refs && !gfx_lean && !fft_on) references(v);

    markers(v);
    if (!v->trig_hidden && !fft_on) position_marker(v->trig_x, trig_colour(v));
    if (v->cursors && !fft_on) cursor_lines(v);

    // The strips stack up from the cards (over the grid's last rows), over the decode strip when it is shown
    int bottom = UI_KEYS_Y - 1, dec_y = bottom - 14;
    if (v->decode[0] && !v->dec_table) bottom = dec_y;
    // No strips under a menu (they would show between it and its card keys), a message box (too many runs with the trim
    // results) or the decode table (the toast then sits low)
    bool menu_open = menu && ui_menu_is_open(menu);
    bool strips = !menu_open && !v->msg_title && !(v->decode[0] && v->dec_table) && !gfx_lean && !fft_on;
    if (gfx_lean && (v->msg_title || v->prog_title[0])) menu_open = false;  // lean: the box alone, not the menu under it
    int load = strip_load(v);
    bool solid = load > LOAD_SOLID;
    if (v->readouts && v->nmeas && strips && load <= LOAD_MOST) meas_strips(v, &bottom, solid);
    if (v->cursors && !fft_on) {
        if (strips) cursor_strip(v, &bottom, solid);
        cursor_tags(v);
    }
    if (v->cal_fb && !fft_on) {  // the record looked wrong: the grid's top right, clear of the V tags (the T tags move down)
        ui_tag(UI_GRID_X + UI_GRID_W - 3 - (gfx_text_width("CAL", &font_small) + 6), UI_GRID_Y + 3, 11, "CAL", &font_small,
               UI_RED, UI_WHITE);
    }
    if (v->seg[0]) ui_tag(UI_GRID_X + 3, UI_GRID_Y + 3, 11, v->seg, &font_small, UI_PANEL, UI_TEXT);
    if (fft_on) {
#ifdef BOARD_HDS242S_V12
        if (v->xy.on) xy_plot(&v->xy);
        else fft_plot(&v->fft);
#endif
    } else if (v->decode[0] && v->dec_table && !gfx_lean) decode_table(v);
    else if (v->decode[0] && !gfx_lean) decode_strip(v, dec_y);

    if (menu_open) {
        ui_menu_draw(menu);
    } else {
        ui_key_t k[4];
        for (int i = 0; i < 4; i++) {  // between key presses the values alone, under the grid (owner, 2026-12-05)
            const char *val = v->key_value[i];
            if (!v->cards && val[0] == 'C' && val[1] == 'H' && val[2] && val[3] == ' ') val += 4;  // the colour says CHn
            k[i] = (ui_key_t){v->cards ? v->key_title[i] : NULL, val[0] ? val : 0, v->key_colour[i],
                              v->key_title[i] != 0 || v->key_value[i][0]};
        }
        if (v->cards) ui_softkeys(k, UI_KEYS_Y, UI_KEYS_H, v->key_sel - 1);  // OpenOSC's cards, over the grid's foot
        else ui_softkeys(k, UI_FOOT_Y, UI_FOOT_H, v->key_sel - 1);
    }
    if (v->toast[0]) {
        int y = bottom - 18 - 6;  // above the strips
        if (menu_open) {  // in the menu's cards' place: its rows stay readable, and menu, cards and toast are too many runs
            gfx_fill(0, UI_KEYS_Y, GFX_W, UI_KEYS_H, UI_BG);
            y = UI_KEYS_Y + (UI_KEYS_H - 18) / 2;
        }
        ui_toast_at(v->toast, UI_ACCENT, y);
    }
    if (v->prog_title[0]) ui_progress_box(v->prog_title, v->progress, v->prog_hint);
    if (v->msg_title) {
        ui_msgbox(v->msg_title, v->msg_text ? v->msg_text : "", UI_ACCENT);
        if (v->msg_keys) {
            ui_softkeys(v->msg_keys, UI_KEYS_Y, UI_KEYS_H, -1);
        } else if (v->msg_confirm) {
            ui_key_t k[4] = {{"Defaults", "Restore", UI_RED, true}, {0}, {0}, {"Dialog", "Cancel", 0, true}};
            ui_softkeys(k, UI_KEYS_Y, UI_KEYS_H, -1);
        }
    }
}
