// Renders mock screens with the UI toolkit to PNG, so layouts can be reviewed without the scope.
// Usage: ui_preview <out dir> [scale]. Pixel value 0 shows a mock FPGA layer (graticule, two traces).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "battest.h"
#include "keys.h"
#include "lcd_runs.h"
#include "png_enc.h"
#include "ui/fonts.h"
#include "ui/gen_screen.h"
#include "ui/gfx.h"
#include "ui/loader_screen.h"
#include "ui/menu.h"
#include "ui/menu_scope.h"
#include "ui/meter_screen.h"
#include "ui/scope_screen.h"
#include "ui/widgets.h"

static uint8_t frame[GFX_FRAME_BYTES];
static uint32_t fpga[GFX_H][GFX_W];  // mock FPGA layer, RGB888
static int scale = 2;

static uint32_t rgb888(uint16_t c) {
    uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    return ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
}

static void trace(int x, int from, int to, uint32_t c) {
    for (int k = from < to ? from : to; k <= (from < to ? to : from); k++) {
        fpga[k][x] = c;
    }
}

// Stock-like graticule: 12 x 8 divisions of 25 px, dots every 5 px; grid and trace colours from palette regs
// C7, CD, C2 and C3, as the FPGA takes them (which grey is which part: a guess)
static void mock_fpga(void) {
    uint32_t edge_c = rgb888(GFX_PALETTE_CD), dot_c = rgb888(gfx_rgb565(UI_FRAME));
    uint32_t ch1_c = rgb888(gfx_rgb565(UI_CH1)), ch2_c = rgb888(gfx_rgb565(UI_CH2));
    memset(fpga, 0, sizeof fpga);
    for (int y = UI_GRID_Y; y < UI_GRID_Y + UI_GRID_H; y++) {
        for (int x = UI_GRID_X; x < UI_GRID_X + UI_GRID_W; x++) {
            int gx = x - UI_GRID_X - 1, gy = y - UI_GRID_Y - 1;
            bool edge = x == UI_GRID_X || x == UI_GRID_X + UI_GRID_W - 1 || y == UI_GRID_Y ||
                        y == UI_GRID_Y + UI_GRID_H - 1;
            bool div = (gx % 25 == 0 && gy % 5 == 0) || (gy % 25 == 0 && gx % 5 == 0);
            if (edge || div) {
                fpga[y][x] = edge ? edge_c : dot_c;
            }
        }
    }
    int py = -1, qy = -1;
    for (int x = UI_GRID_X + 1; x < UI_GRID_X + UI_GRID_W - 1; x++) {
        double t = (x - UI_GRID_X) / 25.0;
        int y = (int)(UI_GRID_Y + 70 - 45 * sin(t * 2 * M_PI / 4.0));
        int q = UI_GRID_Y + 160 + ((int)(t * 2) % 2 ? -25 : 25);
        trace(x, py < 0 ? y : py, y, ch1_c);
        trace(x, qy < 0 ? q : qy, q, ch2_c);
        py = y;
        qy = q;
    }
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len) {
    uint8_t hdr[8];
    put32(hdr, len);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if (len) {
        fwrite(data, 1, len, f);
    }
    uint32_t crc = (uint32_t)crc32(0, hdr + 4, 4);
    crc = (uint32_t)crc32(crc, data, len);
    uint8_t c[4];
    put32(c, crc);
    fwrite(c, 1, 4, f);
}

// The screen as the firmware's own PNG writer makes it (png_enc.c): the 16 colours black, white, C0-CC and CD, the mock FPGA's
// pixels mapped back to them. <name>.fw.png, with its pixels in <name>.fw.raw and its palette in <name>.fw.pal for the
// reader test (test_png_enc.py); the sizes are printed.
static void save_fw(const char *dir, const char *name) {
    uint16_t pal[16] = {0x0000, 0xFFFF};
    for (int i = 0; i < 13; i++) pal[2 + i] = gfx_palette[i];
    pal[15] = GFX_PALETTE_CD;
    static uint8_t rows[PNG_H * PNG_ROW_BYTES];
    for (unsigned y = 0; y < PNG_H; y++) {
        for (unsigned x = 0; x < PNG_W; x++) {
            uint8_t v = gfx_get((int)x, (int)y);
            unsigned idx = 0;
            if (v) {
                idx = v == 1 ? 1U : v == 2 ? 0U : (unsigned)v - 1U;  // value 3-15 is palette register C0-CC: our index 2-14
            } else {
                for (unsigned k = 2; k < 16U; k++) {
                    if (rgb888(pal[k]) == fpga[y][x]) idx = k;
                }
            }
            uint8_t *b = &rows[y * PNG_ROW_BYTES + x / 2U];
            *b = (x & 1U) ? (uint8_t)((*b & 0xF0U) | idx) : (uint8_t)(idx << 4);
        }
    }
    struct png_enc e;
    static uint8_t file[PNG_FILE_MAX + 2048];
    size_t n = 0;
    png_init(&e, pal);
    for (unsigned r = 0; r < PNG_H; r += PNG_ROWS_PER_PIECE) n += png_rows(&e, rows + r * PNG_ROW_BYTES, PNG_ROWS_PER_PIECE, file + n);
    char path[512];
    const char *ext[3] = {"png", "raw", "pal"};
    const void *data[3] = {file, rows, pal};
    size_t len[3] = {n, sizeof rows, sizeof pal};
    for (int k = 0; k < 3; k++) {
        snprintf(path, sizeof path, "%s/%s.fw.%s", dir, name, ext[k]);
        FILE *f = fopen(path, "wb");
        if (!f) {
            perror(path);
            exit(1);
        }
        fwrite(data[k], 1, len[k], f);
        fclose(f);
    }
    printf("firmware PNG %-28s %6zu bytes\n", name, n);
}

// Every screen saved must fit the runs stock's FPGA holds; the fullest ones are listed at the end
static struct { char name[40]; int runs; } fullest[12];
static int over;
static bool ours_only;  // a page only our gateware shows, which keeps the whole frame: counted, not limited

static void check_runs(const char *name) {
    int end, runs = lcd_runs(gfx_frame(), &end);
    if (runs > LCD_RUNS_MAX && !ours_only) {
        over++;
        fprintf(stderr, "FAIL %s: %d colour runs, the FPGA holds %d: the frame ends at row %d\n", name, runs, LCD_RUNS_MAX,
                end / GFX_W);
    }
    const int n = (int)(sizeof fullest / sizeof fullest[0]);
    int i = n;
    while (i > 0 && runs > fullest[i - 1].runs) i--;
    if (i == n) return;
    memmove(&fullest[i + 1], &fullest[i], (size_t)(n - 1 - i) * sizeof fullest[0]);
    snprintf(fullest[i].name, sizeof fullest[i].name, "%s", name);
    fullest[i].runs = runs;
}

static void save(const char *dir, const char *name) {
    check_runs(name);
    save_fw(dir, name);
    int w = GFX_W * scale, h = GFX_H * scale;
    size_t raw_len = (size_t)h * (1 + 3 * (size_t)w);
    uint8_t *raw = malloc(raw_len);
    uint8_t *p = raw;
    for (int y = 0; y < h; y++) {
        *p++ = 0;  // filter: none
        for (int x = 0; x < w; x++) {
            int sx = x / scale, sy = y / scale;
            uint8_t v = gfx_get(sx, sy);
            uint32_t c = v ? rgb888(gfx_rgb565(v)) : fpga[sy][sx];
            *p++ = (uint8_t)(c >> 16);
            *p++ = (uint8_t)(c >> 8);
            *p++ = (uint8_t)c;
        }
    }
    uLongf zlen = compressBound(raw_len);
    uint8_t *z = malloc(zlen);
    compress2(z, &zlen, raw, raw_len, 9);
    char path[512];
    snprintf(path, sizeof path, "%s/%s.png", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(1);
    }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t ihdr[13];
    put32(ihdr, (uint32_t)w);
    put32(ihdr + 4, (uint32_t)h);
    memcpy(ihdr + 8, "\x08\x02\x00\x00\x00", 5);  // 8-bit RGB
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, (uint32_t)zlen);
    chunk(f, "IEND", 0, 0);
    fclose(f);
    free(raw);
    free(z);
    printf("%s\n", path);
}

// Mock settings store behind the menu
static int32_t store[256];
static int32_t get(uint16_t id) { return store[id & 0xFF]; }
static void set(uint16_t id, int32_t v) { store[id & 0xFF] = v; }
static bool enabled(uint16_t id) {  // every row, but the decode ones as scope_ui.c has them
    int p = store[UI_DEC_PROTO & 0xFF];
    bool pair = p == 5 || p == 7 || p == 8;  // RS-485, CAN, Modbus (decode_scpi.h)
    if (id == UI_DEC_INPUT) return pair;
    if (id == UI_DEC_SOURCE) return !pair || store[UI_DEC_INPUT & 0xFF];
    if (id == UI_DEC_BAUD) return p == 1 || (p >= 4 && p <= 8 && p != 7);  // UART, RS-232, RS-485, LIN, Modbus
    if (id == UI_DEC_BITRATE) return p == 7;
    int w = store[UI_TRIG_WHEN & 0xFF];  // pulse width's limits as scope_ui.c greys them: Greater takes the lower
    if (id == UI_TRIG_TUP) return w == 1 || w == 2 || w == 3;
    if (id == UI_TRIG_TLOW) return w != 1 && w != 4;
    if (id == UI_DEC_FORMAT) return p == 1 || p == 4 || p == 5;
    return true;
}
static const char *vdiv_text;  // a fine V/div's name, as scope_ui.c's op_text gives it
static const char *text(uint16_t id) { return id == UI_CH1_VDIV ? vdiv_text : NULL; }
static const ui_menu_ops_t ops = {get, set, 0, enabled, NULL, text};

static void defaults(void) {
    store[UI_CH1_ON] = 1;
    store[UI_METER_HV & 0xFF] = 1;  // the voltage warning's defaults
    store[UI_METER_HV_DC & 0xFF] = 60;
    store[UI_METER_HV_AC & 0xFF] = 30;
    store[UI_CH1_VDIV] = 6;  // 1V
    store[UI_CH1_PROBE] = 1;
    store[UI_CH2_ON] = 1;
    store[UI_CH2_VDIV] = 5;
    store[UI_TB_SCALE] = 16;  // 1ms
    store[UI_TRIG_LEVEL] = 480;
    store[UI_MEAS_FREQ] = store[UI_MEAS_PKPK] = store[UI_MEAS_RMS] = 1;
    store[UI_DISP_READOUTS] = 1;
    store[UI_SYS_BRIGHTNESS] = 7;
    store[UI_SYS_BEEP] = 1;
}

// Image 3's screen (src/ui/scope_screen.c) from a made-up view: CH1 sine at 1 V/div, CH2 square at 500 mV/div
static ui_scope_view_t view;

static void mock_view(void) {
    memset(&view, 0, sizeof view);
    ui_scope_view_t *v = &view;
    v->running = true;
    v->state = "TRIG";
    strcpy(v->timebase, "1.0ms");  // stock's names, as scope.c gives them
    v->trig_ch = 1;
    v->trig_y = 50 + 12;  // CH1 at +2 div, level 480 mV at 1 V/div = 12 counts
    v->battery = -1;
    v->usb = v->ble = true;
    strcpy(v->rate, "500kS/s");  // 1 ms/div: the 8000-sample record is 16 ms, the screen's 12 ms the middle of it
    v->map_len = 8000, v->map_start = 1000, v->map_span = 6000, v->map_trig = 4000;
    v->ch[0] = (ui_scope_ch_t){true, "1V", "DC", "1X", 50};
    v->ch[1] = (ui_scope_ch_t){true, "500mV", "DC", "1X", -40};
    v->readouts = true;
    v->cards = true;  // just after a key; scope-quiet shows the values alone
    v->meas_ch = 1;
    static const char *const names[] = {"Freq", "Pk-pk", "Max", "Min"};
    static const char *const values[] = {"250.0 Hz", "3.600 V", "1.800 V", "-1.800 V"};
    for (int i = 0; i < 4; i++) {
        v->meas_name[i] = names[i];
        strcpy(v->meas_value[i], values[i]);
    }
    v->nmeas = 4;
    // As scope_ui.c: OpenOSC's cards; the trigger's edge and level in the top bar. CH1 selected, Trigger mode
    static const char *const kt[] = {"Scale CH1", "Position", "Trigger", "Analyze"};
    static const char *const kv[] = {"1V 1ms", "DC 1X", "CH1 Auto", "Menu"};
    for (int i = 0; i < 4; i++) {
        v->key_title[i] = kt[i];
        strcpy(v->key_value[i], kv[i]);
    }
    strcpy(v->trig_level, "480mV");
    v->key_colour[0] = v->key_colour[1] = v->key_colour[2] = UI_CH1;
    v->key_sel = 3;
}

// F1 and F2 moved to CH2 (as scope_ui.c fills them)
static void select_ch2(void) {
    view.key_title[0] = "Scale CH2";
    ui_scope_scale_value(view.key_value[0], sizeof view.key_value[0], "500mV", "1ms");
    strcpy(view.key_value[1], "DC 1X");
    view.key_colour[0] = view.key_colour[1] = UI_CH2;
}

static void scope_screen(void) { ui_scope_draw(&view, NULL); }

// The same state in the layout under evaluation (owner, 2026-12-04): soft keys as the footer, carrying the timebase,
// the trigger delay and the trigger; the channels in the top bar. Saved as NAME-keys.


// Two made-up references: R1 a sine of 2 div around +1 div, R3 a square of 1 div around -2.4 div
static bool ref_points(unsigned n, unsigned off, int8_t *buf, unsigned len) {
    for (unsigned i = 0; i < len; i++) {
        float c = (float)((off + i) / 2U);
        buf[i] = n == 0 ? (int8_t)(25.0f + 25.0f * sinf(c * 6.2832f / 120.0f)) : (int8_t)(((off + i) / 2U) % 100U < 50U ? -48 : -72);
    }
    return true;
}

// Image 2's screen (src/ui/meter_screen.c) in a few states, as meter_ui.c fills the view
static ui_meter_view_t mv;

// A made-up history of N points (4 a second) around MID: slow drift of SWING plus noise of NOISE
#define TREND_SLOTS 240
static float hist[TREND_SLOTS], hist_hi[TREND_SLOTS];

static void history(int n, float mid, float swing, float noise, unsigned seed) {
    for (int i = 0; i < n; i++) {
        seed = seed * 1103515245U + 12345U;
        float r = (float)((seed >> 16) & 0x7FFF) / 32767.0f - 0.5f;
        hist[(i + 17) % TREND_SLOTS] = hist_hi[(i + 17) % TREND_SLOTS] = mid + swing * sinf((float)i / 70.0f) + noise * r;
    }
    mv.trend = (ui_trend_t){hist, hist_hi, TREND_SLOTS, 17 % TREND_SLOTS, n, TREND_SLOTS, 0.01f, "V", "1min", UI_CH2};
}

// The cards as meter_ui.c fills them for FUNC (the state pill's name)
static void meter_cards(const char *f) {
    bool cur = f[strlen(f) - 1] == 'A';
    bool v = !strcmp(f, "DC V") || !strcmp(f, "AC V") || !strcmp(f, "AC Hz"), mv_ = strstr(f, "mV") || strstr(f, "mA");
    bool res = !strcmp(f, "RES") || !strcmp(f, "CONT") || !strcmp(f, "DIODE") || !strcmp(f, "CAP");
    mv.key_title[0] = "V", mv.key_title[1] = "Res/Cap", mv.key_title[2] = "A", mv.key_title[3] = cur ? "mA" : "mV";
    mv.key_value[0] = "DC/AC/Hz";
    mv.key_value[1] = UI_OHM_WIDE UI_SPEAKER UI_DIODE " F";
    bool amps = cur && !mv_;
    mv.key_value[2] = mv.key_value[3] = "DC/AC";
    mv.key_sel = (int8_t)(v ? 0 : res ? 1 : amps ? 2 : mv_ ? 3 : -1);
}

static void meter_view(const char *func, int sel, const char *range, const char *reading, const char *unit) {
    memset(&mv, 0, sizeof mv);
    strcpy(mv.func, func);
    mv.have_frame = mv.have = mv.autorange = mv.usb = mv.ble = true;
    static const char *const unranged[] = {"CONT", "DIODE", "DC A", "DC mA", "AC Hz", "4-20mA"};  // as meterfmt_has_ranges
    mv.ranged = true;
    for (unsigned i = 0; i < sizeof unranged / sizeof unranged[0]; i++) {
        if (strcmp(func, unranged[i]) == 0) mv.ranged = false;
    }
    mv.link = UI_LINK_OK;
    mv.battery = 72;
    strcpy(mv.range, range);
    strcpy(mv.reading, reading);
    strcpy(mv.unit, unit);
    strcpy(mv.min, "12.301");
    strcpy(mv.max, "12.377");
    strcpy(mv.avg, "12.344");
    mv.n = 57;
    mv.frames = 1234;
    strcpy(mv.frame_hex, "32 30 39 08 00 00 00 00 00");
    for (int i = 0; i < 4; i++) {
    }
    meter_cards(func);
    (void)sel;
}

static void meter_screens(const char *dir) {
    meter_view("DC V", 0, "20V", "12.345", "V");
    history(TREND_SLOTS, 12.34f, 0.03f, 0.006f, 1);
    mv.trend_seq = 1;
    ui_meter_draw(&mv);
    save(dir, "meter");

    mv.debug = true;
    ui_meter_draw(&mv);
    save(dir, "meter-debug");

    mv.debug = false;  // System opens Settings: here its Meter page
    {
        ui_menu_t m;
        ui_menu_open(&m, &ui_meter_settings, &ops);
        ui_menu_key(&m, KEY_RIGHT);
        ui_meter_draw(&mv);
        ui_menu_draw(&m);
        save(dir, "meter-settings");
    }

    mv.debug = false;  // a longer span: each column is the lowest and highest reading of 2.5 s (10 min)
    for (int i = 0; i < TREND_SLOTS; i++) hist_hi[i] = hist[i] + 0.012f + 0.004f * (float)(i % 7);
    mv.trend.span = "10 min";
    mv.trend_seq = 2;
    ui_meter_draw(&mv);
    save(dir, "meter-trend-10min");
    for (int i = 0; i < TREND_SLOTS; i++) hist_hi[i] = hist[i];
    mv.trend.span = "1min";
    mv.debug = true;

    mv.debug = false;
    mv.big = true;  // the view without the trend (CH1/2)
    ui_meter_draw(&mv);
    save(dir, "meter-big");

    mv.autohold = true;  // auto hold on, waiting for a steady reading: the tag muted
    ui_meter_draw(&mv);
    save(dir, "meter-autohold-armed");
    mv.held = true;  // a reading held: the tag lit (with relative on and the log running, the widest status bar)
    mv.rel = true;
    mv.rec = true;
    strcpy(mv.rel_ref, "12.000V");
    ui_meter_draw(&mv);
    save(dir, "meter-autohold-held");
    mv.autohold = mv.held = mv.rel = mv.rec = false;

    meter_view("CONT", 2, "", "12.4", UI_OHM);
    mv.big = true;
    ui_meter_draw(&mv);
    save(dir, "meter-big-cont");

    meter_view("CAP", 3, "20nF", "10.885", "nF");
    mv.big = true;  // five digits and a two-letter unit: as wide as fits, not 1x
    ui_meter_draw(&mv);
    save(dir, "meter-big-cap");

    meter_view("DIODE", 2, "", "0.5832", "V");
    history(TREND_SLOTS, 0.583f, 0.001f, 0.0005f, 3);
    ui_meter_draw(&mv);
    save(dir, "meter-diode");

    meter_view("RES", 2, "20M" UI_OHM, "OL", "M" UI_OHM);
    mv.ol = true;
    mv.autorange = false;
    strcpy(mv.min, "0.005");  // kept in the reading's range: MOHM, 3 decimals
    strcpy(mv.max, "0.005");
    strcpy(mv.avg, "0.005");
    mv.n = 98;
    mv.battery = -1;
    mv.usb = false;
    history(160, 4710.0f, 4.0f, 3.0f, 2);  // a resistor, then the leads lifted: OL for the last 15 s
    for (int i = 100; i < 160; i++) hist[(i + 17) % TREND_SLOTS] = hist_hi[(i + 17) % TREND_SLOTS] = i < 104 ? __builtin_nanf("") : INFINITY;
    mv.trend.unit = UI_OHM;
    mv.trend.min_span = 1.0f;
    ui_meter_draw(&mv);
    save(dir, "meter-ohm-ol");

    meter_view("AC V", 1, "200V", "100.02", "V");  // 100 V AC: the high-voltage mark, with auto hold armed
    strcpy(mv.min, "99.87");
    strcpy(mv.avg, "100.01");
    strcpy(mv.max, "100.15");
    mv.hv = mv.autohold = true;
    mv.hv_colour = UI_RED;  // Warning color's default, as the unit shows it
    strcpy(mv.dbm, "53.0dBm");  // Meter > dBm at 50 ohm, beside the mark
    ui_meter_draw(&mv);
    save(dir, "meter-hv");
    mv.big = true;  // the same in the big view
    ui_meter_draw(&mv);
    save(dir, "meter-big-hv");

    meter_view("DC A", 0, "10A", "0.512", "A");
    mv.jack = "A jack";
    strcpy(mv.min, "0.498");
    strcpy(mv.max, "0.530");
    strcpy(mv.avg, "0.511");
    mv.current = true;
    mv.bad = 2;
    mv.battery = 12;
    mv.battery_low = true;
    strcpy(mv.toast, "Battery low");
    history(90, 0.512f, 0.012f, 0.004f, 3);
    mv.trend.unit = "A";
    mv.trend.min_span = 0.01f;
    mv.trend.colour = UI_CH2;
    ui_meter_draw(&mv);
    save(dir, "meter-current");
    mv.big = true;
    ui_meter_draw(&mv);
    save(dir, "meter-big-current");
    meter_view("DC mA", 0, "200mA", "51.20", "mA");
    mv.jack = "mA jack";  // the other input: mA functions, as meter_ui.c labels them
    strcpy(mv.min, "49.80");
    strcpy(mv.max, "53.00");
    strcpy(mv.avg, "51.10");
    mv.current = true;
    mv.big = true;
    history(90, 51.2f, 1.2f, 0.4f, 3);
    mv.trend.unit = "mA";
    mv.trend.min_span = 1.0f;
    mv.trend.colour = UI_CH2;
    ui_meter_draw(&mv);
    save(dir, "meter-big-current-ma");
    // the 4-20 mA loop (meter_ui.c loop_fill): the -40..100 C preset at 12 mA, NAMUR on, then Big digits Scaled
    meter_view("4-20mA", 3, "", "12.000", "mA");
    mv.jack = "mA jack";
    mv.current = mv.big = true;
    mv.key_value[3] = "DC/AC/4-20";
    strcpy(mv.loop, "30.0" UI_DEGREE "C 50.0%");
    ui_meter_draw(&mv);
    save(dir, "meter-loop");
    strcpy(mv.reading, "30.0");
    strcpy(mv.unit, UI_DEGREE "C");
    strcpy(mv.loop, "12.000mA 50.0%");
    ui_meter_draw(&mv);
    save(dir, "meter-loop-scaled");
    strcpy(mv.reading, "3.200");
    strcpy(mv.unit, "mA");
    strcpy(mv.loop, "-40.0" UI_DEGREE "C -5.0% FAULT LO");  // the widest state row
    ui_meter_draw(&mv);
    save(dir, "meter-loop-fault");
    {  // its Settings page
        ui_menu_t m;
        ui_menu_open(&m, &ui_meter_settings, &ops);
        ui_menu_key(&m, KEY_RIGHT);
        for (int i = 0; i < 7; i++) ui_menu_key(&m, KEY_DOWN);
        ui_menu_key(&m, KEY_RIGHT);
        ui_meter_draw(&mv);
        ui_menu_draw(&m);
        save(dir, "meter-loop-settings");
    }
    mv.jack = 0;

    // the battery test (meter_ui.c batt_fill), a screen per state
    static const struct {
        const char *name, *kind, *volts;
        uint8_t state, percent;
    } cells[] = {
        {"meter-battery-wait", "", "", BATTEST_WAIT, 5},
        {"meter-battery-good", "AA / AAA", "1.58 V", BATTEST_GOOD, 100},
        {"meter-battery-low", "AA / AAA", "1.25 V", BATTEST_LOW, 60},
        {"meter-battery-flat", "AA / AAA", "1.02 V", BATTEST_FLAT, 20},
        {"meter-battery-18650", "Li-ion 18650", "3.95 V", BATTEST_GOOD, 70},
        {"meter-battery-pack", "Li-ion pack 4S", "14.32 V", BATTEST_LOW, 30},
        {"meter-battery-unsure", "9V block, or empty 3S pack", "9.31 V", BATTEST_UNSURE, 100},
        {"meter-battery-high", "", "48.20 V", BATTEST_HIGH, 100},
        {"meter-battery-reversed", "", "-1.52 V", BATTEST_REVERSED, 5},
    };
    for (unsigned i = 0; i < sizeof cells / sizeof cells[0]; i++) {
        meter_view("DC V", 0, "", "1.580", "V");
        strcpy(mv.func, "BATTERY");
        mv.big = true, mv.ranged = false, mv.key_sel = -1;
        mv.batt = (uint8_t)(cells[i].state + 1), mv.batt_percent = cells[i].percent;
        mv.batt_kind = cells[i].kind;
        strcpy(mv.batt_volts, cells[i].volts);
        ui_meter_draw(&mv);
        save(dir, cells[i].name);
    }

    // a current clamp (meter_ui.c fill), and the widest state row with it: the reference gives way
    meter_view("CLAMP AC", 0, "200mV", "12.345", "A");
    meter_cards("AC mV");
    mv.big = true;
    strcpy(mv.clamp, "10mV/A");
    ui_meter_draw(&mv);
    save(dir, "meter-clamp");
    mv.hv = mv.autohold = mv.rel = true;
    mv.autorange = false;
    mv.hv_colour = UI_RED;
    strcpy(mv.rel_ref, "-12.345A");
    strcpy(mv.clamp, "1234.56mV/A");
    ui_meter_draw(&mv);
    save(dir, "meter-clamp-widest");
    {
        ui_menu_t m;
        ui_menu_open(&m, &ui_meter_settings, &ops);
        ui_menu_key(&m, KEY_RIGHT);
        for (int i = 0; i < 13; i++) ui_menu_key(&m, KEY_DOWN);
        store[UI_METER_CLAMP] = 1, store[UI_METER_CLAMP_FACTOR] = 6670;
        ui_menu_key(&m, KEY_RIGHT);
        ui_meter_draw(&mv);
        ui_menu_draw(&m);
        save(dir, "meter-clamp-settings");
        ui_menu_key(&m, KEY_BACK);
        ui_menu_key(&m, KEY_DOWN);
        store[UI_METER_ALARM] = 3, store[UI_METER_ALARM_UNIT] = 5, store[UI_METER_ALARM_HIGH] = 99999999, store[UI_METER_ALARM_LOW] = -99999999;
        ui_menu_key(&m, KEY_RIGHT);
        ui_menu_key(&m, KEY_DOWN);
        ui_menu_key(&m, KEY_DOWN);
        ui_menu_key(&m, KEY_RIGHT);  // editing the high limit
        ui_meter_draw(&mv);
        ui_menu_draw(&m);
        save(dir, "meter-alarm-settings");
        store[UI_METER_ALARM] = store[UI_METER_ALARM_UNIT] = store[UI_METER_ALARM_HIGH] = store[UI_METER_ALARM_LOW] = 0;
        store[UI_METER_CLAMP] = store[UI_METER_CLAMP_FACTOR] = 0;
    }

    meter_view("DC mV", 0, "200mV", "-0.42", "mV");
    mv.hold = mv.rel = true;
    strcpy(mv.rel_ref, "48.31mV");
    strcpy(mv.min, "-0.51");
    strcpy(mv.max, "0.37");
    strcpy(mv.avg, "-0.05");
    history(60, -0.00005f, 0.0003f, 0.0003f, 4);
    mv.trend.min_span = 0.0002f;
    ui_meter_draw(&mv);
    save(dir, "meter-hold-rel");

    meter_view("AC V", 1, "200V", "-199.99", "mV");
    strcpy(mv.reading, "230.4");
    strcpy(mv.unit, "V");
    strcpy(mv.min, "226.1");
    strcpy(mv.max, "234.9");
    strcpy(mv.avg, "230.3");
    mv.n = 1873;
    history(TREND_SLOTS, 230.3f, 0.8f, 7.0f, 5);
    mv.trend.min_span = 1.0f;
    ui_meter_draw(&mv);
    save(dir, "meter-ac-noisy");

    meter_view("DC mV", 0, "200mV", "-199.99", "mV");  // widest reading
    mv.bad = 1;
    strcpy(mv.min, "-199.99");
    strcpy(mv.max, "-185.02");
    strcpy(mv.avg, "-190.47");
    mv.n = 20;
    history(20, -0.19f, 0.002f, 0.004f, 6);
    ui_meter_draw(&mv);
    save(dir, "meter-widest");

    mv.big = true;  // too wide for 3/2: a smaller step
    ui_meter_draw(&mv);
    save(dir, "meter-big-widest");

    meter_view("DC V", 0, "20V", "3.951", "V");  // charging: the bolt
    mv.battery = 50;
    mv.battery_charging = true;
    ui_meter_draw(&mv);
    save(dir, "meter-charging");

    meter_view("AC Hz", 1, "", "1.4998", "MHz");  // command 05 enabled: F1 cycles DC, AC, Hz
    strcpy(mv.min, "1.4991");
    strcpy(mv.max, "1.5002");
    strcpy(mv.avg, "1.4997");
    history(TREND_SLOTS, 1.4998e6f, 0.0003e6f, 0.0002e6f, 8);
    mv.trend.unit = "Hz";
    ui_meter_draw(&mv);
    save(dir, "meter-ac-hz");

    meter_view("DC V", 0, "", "", "");
    mv.have = mv.have_frame = false;
    mv.link = UI_LINK_DOWN;
    mv.n = 0;
    mv.frames = 0;
    mv.frame_hex[0] = 0;
    strcpy(mv.min, "----");
    strcpy(mv.max, "----");
    strcpy(mv.avg, "----");
    ui_meter_draw(&mv);
    save(dir, "meter-nolink");
}

static void state_shot(const char *dir, const char *name) {
    ui_meter_draw(&mv);
    save(dir, name);
}

// The state row (meter_ui.c live_fill, limits_fill): Hold, auto hold and REL in volts and current, the live reading
// beside a held one, the limit alarm's limits with and without room
static void state_rows(const char *dir) {
    meter_view("DC V", 0, "20V", "12.345", "V");
    mv.big = mv.hold = true;
    strcpy(mv.live, "12.351");
    state_shot(dir, "state-hold-volts");
    mv.rel = true;
    strcpy(mv.reading, "-0.055"), strcpy(mv.rel_ref, "12.400V"), strcpy(mv.live, "-0.049");
    state_shot(dir, "state-hold-rel-volts");
    mv.hold = false, mv.autohold = mv.held = true;
    state_shot(dir, "state-autohold-rel-volts");
    mv.rel = false;
    strcpy(mv.reading, "12.345"), strcpy(mv.live, "0.012");
    state_shot(dir, "state-autohold-volts");
    mv.held = mv.autohold = false, mv.rel = true;
    mv.live[0] = 0;
    strcpy(mv.reading, "-0.055");
    state_shot(dir, "state-rel-volts");
    mv.alarm = 2, strcpy(mv.limits, "<-0.1 >0.1V");
    state_shot(dir, "state-rel-limits");
    meter_view("RES", 2, "2M" UI_OHM, "986.2", "k" UI_OHM);
    mv.big = mv.hold = true;
    strcpy(mv.live, "1.234M" UI_OHM);
    state_shot(dir, "state-hold-other-unit");

    meter_view("AC V", 1, "200V", "100.02", "V");
    mv.big = mv.hold = mv.hv = true;
    mv.hv_colour = UI_RED;
    strcpy(mv.dbm, "42.2dBm 600" UI_OHM), strcpy(mv.live, "100.15");
    state_shot(dir, "state-hold-dbm-hv");

    meter_view("CLAMP DC", 0, "200mV", "12.345", "A");
    mv.big = mv.autohold = mv.held = true;
    strcpy(mv.clamp, "66.7mV/A"), strcpy(mv.live, "12.351");
    state_shot(dir, "state-autohold-clamp");

    for (int ma = 0; ma < 2; ma++) {  // the current functions: the A jack, then mA with the wider texts
        char name[48];
        meter_view(ma ? "DC mA" : "DC A", 0, ma ? "200mA" : "10A", ma ? "151.23" : "0.512", ma ? "mA" : "A");
        mv.big = mv.current = true;
        mv.jack = ma ? "mA jack" : "A jack";
#define CURRENT_SHOT(what) snprintf(name, sizeof name, "state-%s-%s", what, ma ? "ma" : "a"), state_shot(dir, name)
        strcpy(mv.live, ma ? "151.25" : "0.515");
        mv.hold = true;
        CURRENT_SHOT("hold");
        mv.hold = false, mv.autohold = mv.held = true;
        CURRENT_SHOT("autohold");
        mv.rel = true;
        strcpy(mv.reading, ma ? "0.23" : "0.012"), strcpy(mv.live, ma ? "0.25" : "0.015");
        strcpy(mv.rel_ref, ma ? "151.00mA" : "500.0mA");
        CURRENT_SHOT("autohold-rel");
        mv.held = mv.autohold = false, mv.hold = true;
        CURRENT_SHOT("hold-rel");
        mv.hold = false, mv.live[0] = 0;
        CURRENT_SHOT("rel");
        mv.rel = false, mv.autohold = true;
        CURRENT_SHOT("autohold-armed");
        mv.autohold = false;
        strcpy(mv.reading, ma ? "151.23" : "0.512");
        mv.battery = 12, mv.battery_low = true;
        CURRENT_SHOT("battery-low");
        mv.battery_charging = true;
        CURRENT_SHOT("battery-low-charging");
        mv.battery = 72, mv.battery_low = mv.battery_charging = false;
        mv.alarm = 3, strcpy(mv.limits, ma ? "<4 >150mA" : "<0.1 >0.5A");
        CURRENT_SHOT("limits");
#undef CURRENT_SHOT
    }
    meter_view("4-20mA", 3, "", "12.000", "mA");
    mv.jack = "mA jack";
    mv.big = mv.current = mv.hold = true;
    strcpy(mv.loop, "50.0%"), strcpy(mv.live, "12.016");
    state_shot(dir, "state-hold-loop");
    mv.hold = false, mv.autohold = mv.held = true;
    state_shot(dir, "state-autohold-loop");
    mv.hold = true, mv.autohold = mv.held = false;
    strcpy(mv.loop, "30.0" UI_DEGREE "C 50.0%");
    state_shot(dir, "state-hold-loop-units");
    strcpy(mv.reading, "3.200"), strcpy(mv.loop, "-40.0" UI_DEGREE "C -5.0% FAULT LO"), strcpy(mv.live, "3.208");
    state_shot(dir, "state-hold-loop-fault");

    meter_view("DC V", 0, "20V", "12.345", "V");
    mv.big = true, mv.alarm = 2;
    strcpy(mv.limits, "<11.5 >12.6V");
    state_shot(dir, "state-limits-room");
    mv.alarm = 3, strcpy(mv.limits, ">12V");
    state_shot(dir, "state-limits-alarm");
    meter_view("AC V", 1, "200V", "100.02", "V");
    mv.big = mv.autohold = mv.hv = true, mv.alarm = 2;
    mv.hv_colour = UI_RED;
    strcpy(mv.dbm, "42.2dBm 600" UI_OHM), strcpy(mv.limits, "<90.125 >110.25V");
    state_shot(dir, "state-limits-no-room");

    meter_view("DC V", 0, "20V", "-0.055", "V");  // the trend view
    mv.alarm = 2, strcpy(mv.limits, "<-0.1 >0.1V");
    history(TREND_SLOTS, -0.05f, 0.03f, 0.006f, 1);
    state_shot(dir, "state-trend-limits");
    mv.hold = mv.rel = true, mv.alarm = 1, mv.limits[0] = 0;
    strcpy(mv.rel_ref, "12.400V");
    state_shot(dir, "state-trend-hold-rel");
}

// Min, Avg and Max in every function, side by side the same: usual values, then the widest meter_ui.c stat gives
static void stats_rows(const char *dir) {
    static const struct { const char *name, *func, *range, *reading, *unit, *min, *avg, *max; } f[] = {
        {"volts", "DC V", "20V", "12.345", "V", "12.301", "12.344", "12.377"}, {"millivolts", "DC mV", "200mV", "-199.99", "mV", "-199.99", "-190.47", "-185.02"},
        {"amps", "DC A", "10A", "0.512", "A", "0.498", "0.511", "0.530"}, {"milliamps", "DC mA", "200mA", "151.23", "mA", "149.80", "151.10", "153.00"},
        {"ohms", "RES", "200" UI_OHM, "100.0", UI_OHM, "99.8", "4.71M" UI_OHM, "20.1M" UI_OHM}, {"megohms", "RES", "20M" UI_OHM, "OL", "M" UI_OHM, "4.708", "4.711", "4.716"},
        {"farads", "CAP", "20" UI_MICRO "F", "10.885", UI_MICRO "F", "10.870", "10.882", "10.891"}, {"hertz", "AC Hz", "", "1.4998", "MHz", "1.4991", "1.4997", "1.5002"},
        {"none", "DC V", "20V", "", "", "----", "----", "----"},
        {"widest", "AC Hz", "", "-50.00", "Hz", "-88MHz", "-880kHz", "8.88MHz"}};
    for (unsigned i = 0; i < 2 * sizeof f / sizeof f[0]; i++) {
        unsigned k = i / 2;
        char name[48];
        meter_view(f[k].func, 0, f[k].range, f[k].reading, f[k].unit);
        mv.current = f[k].func[strlen(f[k].func) - 1] == 'A';
        mv.jack = !mv.current ? 0 : f[k].unit[0] == 'm' ? "mA jack" : "A jack";
        mv.have = f[k].reading[0] != 0;
        strcpy(mv.min, f[k].min), strcpy(mv.avg, f[k].avg), strcpy(mv.max, f[k].max);
        mv.n = !mv.have ? 0 : k % 2 ? 1873 : 123456;
        mv.big = !(i % 2);
        if (!mv.big) history(TREND_SLOTS, 0.0f, 1.0f, 0.2f, 9);
        snprintf(name, sizeof name, "stats-%s-%s", mv.big ? "big" : "trend", f[k].name);
        state_shot(dir, name);
    }
}

// The generator screen (src/ui/gen_screen.c) as gen_ui.c fills it
static void gen_screens(const char *dir) {
    ui_gen_view_t g;
    memset(&g, 0, sizeof g);
    g.on = true;
    g.usb = true;
    g.battery = 80;
    g.shape = UI_GEN_SINE;
    g.freq_hz = 1000;
    g.amp_mv = 1000;
    g.duty = 50;
    g.symmetry = 100;
    g.sel = 1;
    ui_gen_draw(&g);
    save(dir, "gen");
    g.lent_mv = 3300;
    ui_gen_draw(&g);
    save(dir, "gen-lent");
    g.lent_mv = 0;
    {
        ui_menu_t m;  // System opens the shared System page
        store[UI_SYS_BRIGHTNESS & 0xFF] = 5;
        ui_menu_open(&m, &ui_system_menu, &ops);
        ui_gen_draw(&g);
        ui_menu_draw(&m);
        save(dir, "gen-system");
    }

    g.shape = UI_GEN_PULSE;  // duty row, editing the frequency in place
    g.freq_hz = 25000;
    g.amp_mv = 3300;
    g.offset_mv = 1650;
    g.duty = 25;
    g.editing = true;
    ui_numedit_begin(&g.edit, 25000, 1, 10000000, 0, 8, "Hz");
    ui_numedit_key(&g.edit, KEY_LEFT);
    ui_gen_draw(&g);
    save(dir, "gen-pulse-edit");

    ui_numedit_begin(&g.edit, 25000, 1, 10000000, 0, 8, "Hz");  // the same, still on the 1-2-...-9 grid
    ui_numedit_grid(&g.edit);
    ui_gen_draw(&g);
    save(dir, "gen-freq-grid");

    memset(&g, 0, sizeof g);  // off, a ramp at 25 % symmetry, negative offset, the toast after F4
    g.battery = -1;
    g.shape = UI_GEN_RAMP;
    g.freq_hz = 1234567;  // shown to the hertz
    g.amp_mv = 2000;
    g.offset_mv = -1500;
    g.symmetry = 25;
    g.duty = 50;
    g.sel = 5;
    strcpy(g.toast, "Output OFF");
    ui_gen_draw(&g);
    save(dir, "gen-ramp-off");

    memset(&g, 0, sizeof g);  // the triangle: no symmetry row
    g.battery = 80;
    g.on = true;
    g.shape = UI_GEN_TRI;
    g.freq_hz = 20;
    g.amp_mv = 2000;
    g.symmetry = 100;
    ui_gen_draw(&g);
    save(dir, "gen-triangle");

    memset(&g, 0, sizeof g);  // a 50 ohm load selected: figures at the load, 50 ohm in the status bar
    g.battery = 80;
    g.on = true;
    g.shape = UI_GEN_SINE;
    g.freq_hz = 1000000;
    g.amp_mv = 2500;
    g.load50 = true;
    g.sel = 4;
    ui_gen_draw(&g);
    save(dir, "gen-load-50");

    memset(&g, 0, sizeof g);  // a library shape: Arb with its Wave row selected
    g.battery = 80;
    g.on = true;
    g.shape = UI_GEN_ARB;
    g.arb = 6;
    g.freq_hz = 100000;
    g.amp_mv = 4000;
    g.sel = 4;
    ui_gen_draw(&g);
    save(dir, "gen-arb");

    static uint16_t codes[1024];  // the host's table (SOUR:ARB:DATA): a staircase of 8 points, its Wave row selected
    for (int i = 0; i < 8; i++) codes[i] = (uint16_t)(i * 4095 / 7);
    g.codes = codes;
    g.points = 8;
    g.rate = 8000;
    g.freq_hz = 1000;
    g.amp_mv = 2000;
    g.offset_mv = 500;
    ui_gen_draw(&g);
    save(dir, "gen-user");

    for (int i = 0; i < 1024; i++) {  // 1024 points, a burst over a slow sine, editing the sample rate (F2)
        float s = sinf(6.2831853f * (float)i / 1024.0f), b = i > 300 && i < 500 ? 0.4f * sinf((float)i * 0.9f) : 0;
        codes[i] = (uint16_t)(2047.5f + 1800.0f * (0.7f * s + b));
    }
    g.points = 1024;
    g.rate = 1024000;
    g.freq_hz = 1000;
    g.offset_mv = 0;
    g.sel = 1;
    g.editing = true;
    ui_numedit_begin(&g.edit, 1024000, 1, 20000000, 0, 8, "S/s");
    ui_gen_draw(&g);
    save(dir, "gen-user-rate");
    g.editing = false;
    g.codes = NULL;

    g.toast[0] = 0;
    g.battery = 5;
    g.battery_low = true;
    g.shape = UI_GEN_SQUARE;  // a fallback record: amplitude and offset fixed
    g.levels_fixed = true;
    g.amp_mv = 1000;
    g.offset_mv = 0;
    g.freq_hz = 0;
    g.freq_mhz = 400;  // 0.4 Hz, set over SCPI: shown to the millihertz, with its period
    g.on = true;
    g.sel = 2;
    ui_gen_draw(&g);
    save(dir, "gen-square-fixed");
}

static void press(ui_menu_t *m, const int *keys, int n) {
    for (int i = 0; i < n; i++) {
        ui_menu_key(m, keys[i]);
    }
}

static void palette_screen(void) {
    static const char *const names[16] = {"0 clear", "1 white", "2 black", "3 bg", "4 panel", "5 frame",
                                          "6 select", "7 text", "8 muted", "9 accent", "10 ch1", "11 ch2",
                                          "12 green", "13 red", "14 violet", "15 pink"};
    gfx_clear(UI_BG);
    for (int i = 0; i < 16; i++) {
        int x = 8 + (i % 4) * 78, y = 6 + (i / 4) * 32;
        gfx_fill(x, y, 70, 16, (uint8_t)i);
        gfx_rect(x, y, 70, 16, UI_FRAME);
        gfx_text(x, y + 18, names[i], &font_small, UI_TEXT);
    }
    gfx_text(8, 136, "small 6x10: AaBb 0123 " UI_MICRO UI_OHM UI_DEGREE UI_PLUSMINUS " " UI_EDGE_RISE UI_EDGE_FALL
             UI_TRI_UP UI_TRI_DOWN UI_TRI_RIGHT UI_ARROW_LEFT UI_ARROW_RIGHT, &font_small, UI_TEXT);
    gfx_text(8, 150, "medium 7x13B: AaBb 0123 " UI_MICRO "s " UI_OHM " " UI_EDGE_RISE UI_EDGE_FALL UI_TRI_UP
             UI_TRI_DOWN UI_TRI_RIGHT, &font_medium, UI_TEXT);
    gfx_text(8, 172, "large (own):", &font_small, UI_MUTED);
    gfx_text(8, 186, "-0.123 OL 45:E", &font_large, UI_ACCENT);
}

static uint8_t ref_load;  // full_scope's references
// The fullest screens: the widest texts, and everything that can be on at once (the colour runs' worst cases)
static void full_scope(const char *dir, const char *name, int nmeas, bool both, bool cursors, bool decode, const char *toast) {
    static const char *const names[] = {"Pk-pk", "Mean", "Period", "Min", "Freq", "Rise", "Duty", "Amp"};
    static const char *const values[] = {"-888.8 mV", "-888.8 mV", "888.8 ms", "-888.8 mV", "~888.8 kHz", ">888.8 us", "88.8 %", "-888.8 mV"};
    mock_view();
    for (int i = 0; i < nmeas; i++) {
        view.meas_name[i] = names[i];
        strcpy(view.meas_value[i], values[i]);
        if (i < UI_SCOPE_MEAS_BOTH) strcpy(view.meas_value2[i], values[i]);
    }
    view.nmeas = (uint8_t)nmeas;
    view.meas_both = both;
    view.gen = true;
    view.battery = 88;
    view.trig_two = true;
    strcpy(view.trig_level, "-888.8mV");
    if (cursors) {
        view.cursors = true;
        view.cur_ch = 1;
        view.cur_x[0] = 75, view.cur_x[1] = 175;
        view.cur_y[0] = 95, view.cur_y[1] = -95;
        view.cur_s_per_col = 8.888e-6f;
        view.cur_v_per_count = 0.04677f;
        view.key_title[3] = "Cursor";
        strcpy(view.key_value[3], "T1+2");
    }
    if (decode) {
        strcpy(view.decode, "UART 9600");
        view.dec_colour = UI_CH1;
        for (int x = 64; x + 15 < 300; x += 17) {
            ui_dec_label_t *l = &view.labels[view.nlabels++];
            *l = (ui_dec_label_t){(int16_t)x, (int16_t)(x + 15), "4B", view.nlabels % 2 == 0};
        }
    }
    strcpy(view.toast, toast);
    view.refs = ref_load;
    for (int n = 0; ref_load && n < UI_SCOPE_REFS; n++) view.ref_gain[n] = 1.0f;
    scope_screen();
    save(dir, name);
}

static int full_row;  // 0 HOLD, REL and dBm; 1 the longest limits; 2 the same in the big view; 3 big, live and dBm; 4 a clamp, REL and auto hold
static void full_meter(const char *dir, const char *name, int kind, bool debug) {  // KIND 0 noise, 1 spikes, 2 a square
    meter_view("DC mV", 0, "200mV", "-188.88", "mV");
    strcpy(mv.min, "-188.88");
    strcpy(mv.max, "-188.88");
    strcpy(mv.avg, "-188.88");
    mv.battery = 88;
    mv.rel = mv.rec = mv.hold = mv.hv = true;
    strcpy(mv.rel_ref, "-188.88 mV");
    strcpy(mv.dbm, "-88.8dBm 600" UI_OHM);
    strcpy(mv.toast, "Auto hold: holds steady values");
    mv.debug = debug;
    mv.bad = debug;
    if (full_row) {
        mv.rel = mv.hold = mv.hv = mv.autorange = false;
        mv.alarm = 1;  // (AL): the widest top bar
        mv.autohold = true, mv.held = full_row > 2;
        mv.big = full_row == 2 || full_row == 3 || (full_row == 4 && kind == 3);
        strcpy(mv.func, full_row < 3 ? "RES" : full_row == 3 ? "AC mV" : "CLAMP DC");
        if (full_row != 3) mv.dbm[0] = 0;
        if (full_row < 3) strcpy(mv.range, "200k" UI_OHM), strcpy(mv.limits, "<-88888.888 >88888.888k" UI_OHM);
        if (full_row == 3) strcpy(mv.live, "-188.88mV");
        if (full_row == 4) mv.rel = true, strcpy(mv.unit, "A"), strcpy(mv.clamp, "8888.88mV/A"), strcpy(mv.rel_ref, "-188.88mA");
    }
    history(TREND_SLOTS, 0.0f, 0.0f, 1.0f, 7);
    for (int i = 0; kind && i < TREND_SLOTS; i++) {
        if (kind == 2) hist[i] = i / 8 % 2 ? 0.5f : -0.5f;
        else if (i % 2) hist[i] = -0.5f;
        hist_hi[i] = hist[i];
    }
    ui_meter_draw(&mv);
    save(dir, name);
}

// Every menu page under ROOT, on each row, its values the widest: counted only, a picture each would be too many
static const ui_page_t *walked[64];
static int nwalked;

static void menu_pages(const ui_page_t *page, void (*draw)(const ui_menu_t *m)) {
    for (int i = 0; i < nwalked; i++) {
        if (walked[i] == page) return;
    }
    if (nwalked == 64) abort();
    walked[nwalked++] = page;
    int32_t was[256];
    memcpy(was, store, sizeof was);
    for (int i = 0; i < page->count; i++) {
        const ui_item_t *it = &page->items[i];
        int32_t *v = &store[it->id & 0xFF];
        if (it->kind == UI_ITEM_NUMBER) {
            const ui_num_t *n = it->ref;
            *v = n->min < 0 && -n->min >= n->max ? n->min : n->max;
        } else if (it->kind == UI_ITEM_CHOICE) {
            const char *const *c = it->ref;
            *v = 0;
            for (int k = 1; c[k]; k++) {
                if (gfx_text_width(c[k], &font_medium) > gfx_text_width(c[*v], &font_medium)) *v = k;
            }
        }
    }
    for (int i = 0; i < page->count; i++) {
        ui_menu_t m;
        char name[40];
        ui_menu_open(&m, page, &ops);
        for (int k = 0; k < i; k++) ui_menu_key(&m, KEY_DOWN);
        draw(&m);
        ours_only = page == &ui_trigger_menu && page->items[0].id == UI_TRIG_KIND;
        snprintf(name, sizeof name, "%s %.20s row %d", ours_only ? "our menu" : "menu", page->title, i + 1);
        check_runs(name);
    }
    ours_only = false;
    memcpy(store, was, sizeof was);
    for (int i = 0; i < page->count; i++) {
        if (page->items[i].kind == UI_ITEM_MENU) menu_pages(page->items[i].ref, draw);
    }
}

static void menu_on_scope(const ui_menu_t *m) { ui_scope_draw(&view, m); }
static void menu_on_meter(const ui_menu_t *m) {
    ui_meter_draw(&mv);
    ui_menu_draw(m);
}

static void full_screens(const char *dir) {
    static const char longest[] = "Waiting for trigger: Stop again to end";
    full_scope(dir, "full-meas", 8, false, false, false, "");
    full_scope(dir, "full-both", 4, true, false, false, "");
    full_scope(dir, "full-both-toast", 4, true, false, false, longest);
    full_scope(dir, "full-both-decode", 4, true, false, true, "");
    full_scope(dir, "full-meas-decode", 8, false, false, true, "");
    full_scope(dir, "full-cursors-4", 4, false, true, false, "");
    full_scope(dir, "full-cursors-4-decode", 4, false, true, true, "");
    full_scope(dir, "full-cursors-meas", 8, false, true, false, "");
    full_scope(dir, "full-cursors-both", 4, true, true, false, "");
    ui_progress_box("Hold to power off", 430, "release to cancel");  // power_ui.c's box over it
    save(dir, "full-cursors-both-power");
    full_scope(dir, "full-cursors-both-decode", 4, true, true, true, "");
    full_scope(dir, "full-everything", 4, true, true, true, longest);
    ui_scope_ref_reader(ref_points);
    view.refs = 0x05;
    for (int n = 0; n < UI_SCOPE_REFS; n++) view.ref_gain[n] = 1.0f;
    scope_screen();
    save(dir, "full-everything-refs");
    // Every load of strips with one reference and with two
    static const struct { int n; bool both, cursors, decode; } loads[] = {
        {4, true, true, false}, {8, false, true, false}, {6, false, true, false}, {3, true, true, false}, {2, true, true, false},
        {4, false, true, true}, {2, false, true, true}, {2, true, true, true}, {8, false, false, true}, {4, true, false, true}, {4, true, false, false},
    };
    for (unsigned i = 0; i < 2 * sizeof loads / sizeof loads[0]; i++) {
        char name[40];
        snprintf(name, sizeof name, "full-refs-%u", i);
        ref_load = i % 2 ? 0x05 : 0x01;
        full_scope(dir, name, loads[i / 2].n, loads[i / 2].both, loads[i / 2].cursors, loads[i / 2].decode, "");
    }
    ref_load = 0;
    full_scope(dir, "full-everything", 4, true, true, true, longest);
    view.refs = 0x05;
    for (int n = 0; n < UI_SCOPE_REFS; n++) view.ref_gain[n] = 1.0f;

    ui_menu_t m;  // a long menu page over the cursors and references
    ui_menu_open(&m, &ui_settings_menu, &ops);
    press(&m, (const int[]){KEY_UP, KEY_RIGHT, KEY_DOWN, KEY_DOWN}, 4);
    ui_scope_draw(&view, &m);
    save(dir, "full-menu-system");
    view.toast[0] = 0;  // a toast takes the cards' place: fewer runs
    static const ui_page_t *const roots[] = {&ui_settings_menu, &ui_analyze_menu, &ui_reference_menu, &ui_gen_menu};
    ui_acq_offer(true, true, true);
    ui_disp_offer(true);
    for (int kind = -3; kind <= 6; kind += 3) {  // the Trigger page with stock's rows, then of our gateware's kinds
        ui_trig_rows(kind >= 0, (unsigned)(kind < 0 ? 0 : kind));
        nwalked = 0;
        for (unsigned i = 0; i < sizeof roots / sizeof roots[0]; i++) menu_pages(roots[i], menu_on_scope);
    }
    ui_trig_rows(false, 0);
    ui_acq_offer(false, false, false);
    ui_disp_offer(false);

    mock_view();
    view.cards = false;
    view.gen = true;
    view.battery = 88;
    view.msg_title = "Trim results";  // the widest cells
    view.msg_text = "Range\tCH1mV\tCH2mV\t5A\tdB\n10mV\t-2.8\t-2.8\t28\t-68.8\n20mV\t-3.8\t-3.8\t28\t-68.8\n"
                    "50mV\t-8.8\t-8.8\t28\t-68.8\n100mV\t-18.8\t-18.8\t28\t-68.8\n200mV\t-38.8\t-38.8\t28\t-68.8\n"
                    "500mV\t-88.8\t-88.8\t28\t-68.8\n1V\t-88.8\t-88.8\t28\t-68.8\n2V\t-288.8\t-288.8\t28*\t-48.8\n"
                    "5V\t-388.8\t-388.8\t28c\t--\n10V\t-888.8\t-888.8\t28c\t--";
    scope_screen();
    save(dir, "full-selfcal-results");
    mock_view();

    full_meter(dir, "full-meter-noise", 0, false);
    full_meter(dir, "full-meter-spikes", 1, false);
    full_meter(dir, "full-meter-square", 2, false);
    full_meter(dir, "full-meter-debug", 0, true);
    // Each other row, over each trend (one is enough in the big view), and the menus over its fullest
    static const struct { const char *name; int row, kind; bool debug; } full[] = {
        {"full-meter-limits", 1, 0, false}, {"full-meter-big-limits", 2, 0, false}, {"full-meter-live", 3, 0, false},
        {"full-meter-clamp", 4, 0, false}, {"full-meter-clamp-debug", 4, 0, true}, {"full-meter-big-clamp-debug", 4, 3, true},
        {"full-meter-debug", 0, 0, true}};
    for (unsigned i = 0; i < sizeof full / sizeof full[0]; i++) {
        full_row = full[i].row;
        for (int kind = 2; kind >= 0 && !full[i].kind; kind--) full_meter(dir, full[i].name, kind, full[i].debug);
        if (full[i].kind) full_meter(dir, full[i].name, full[i].kind, full[i].debug);
        nwalked = 0;
        if (full_row < 3) menu_pages(&ui_meter_settings, menu_on_meter);  // under 3's and 4's top bars the loop's page passes it: docs/todo.md
    }

    ui_gen_view_t g;
    memset(&g, 0, sizeof g);
    g.usb = g.ble = g.load50 = true;
    g.battery = 88;
    g.shape = UI_GEN_RAMP;
    g.freq_hz = 888888;
    g.amp_mv = 2888;
    g.offset_mv = -888;
    g.symmetry = 88;
    g.sel = 5;
    strcpy(g.toast, "Amplitude limited to 2.888 V");
    ui_gen_draw(&g);
    save(dir, "full-gen");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <out dir> [scale]\n", argv[0]);
        return 2;
    }
    if (argc > 2) {
        scale = atoi(argv[2]) > 0 ? atoi(argv[2]) : 1;
    }
    gfx_init(frame);
    mock_fpga();
    defaults();
    mock_view();

    scope_screen();
    save(argv[1], "scope");
    view.cards = false;
    scope_screen();
    save(argv[1], "scope-quiet");
    view.cards = true;

    ui_menu_t m;
    ui_menu_open(&m, &ui_settings_menu, &ops);
    static const int to_level[] = {KEY_DOWN, KEY_DOWN, KEY_RIGHT, KEY_DOWN, KEY_DOWN};
    press(&m, to_level, 5);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger");

    static const int edit[] = {KEY_RIGHT, KEY_RIGHT, KEY_UP, KEY_UP};
    press(&m, edit, 4);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-edit");

    ui_menu_open(&m, &ui_settings_menu, &ops);
    static const int to_meas[] = {KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_RIGHT,
                                  KEY_UP, KEY_UP, KEY_UP};
    press(&m, to_meas, 9);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-measure");

    ui_menu_open(&m, &ui_settings_menu, &ops);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-root");

    ui_acq_offer(true, true, true);  // our gateware's Acquire page: Hi-res, Average and its number
    store[UI_ACQ_MODE & 0xFF] = 3;
    store[UI_ACQ_AVG & 0xFF] = 2;
    ui_menu_open(&m, &ui_settings_menu, &ops);
    press(&m, (const int[]){KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_RIGHT}, 5);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-acquire-ours");
    press(&m, (const int[]){KEY_RIGHT, KEY_DOWN, KEY_DOWN}, 3);  // Segments
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-acquire-segments");
    strcpy(view.seg, "7/25  12.3456ms  +43.210" UI_MICRO "s");
    ui_scope_draw(&view, 0);
    save(argv[1], "scope-segment");
    strcpy(view.seg, "200/200  237.0369ms  +999.9999ms");
    view.cal_fb = true;
    ui_scope_draw(&view, 0);
    save(argv[1], "scope-segment-long");
    view.cal_fb = false;
    view.seg[0] = 0;
    for (unsigned ours = 0; ours < 2; ours++) {  // Display: stock's rows, then ours with four more
        ui_disp_offer(ours);
        store[UI_DISP_PERSIST & 0xFF] = store[UI_DISP_INTERP & 0xFF] = 1;
        ui_menu_open(&m, &ui_settings_menu, &ops);
        while (strcmp(m.stack[0].page->items[m.stack[0].sel].name, "Display")) press(&m, (const int[]){KEY_DOWN}, 1);
        press(&m, (const int[]){KEY_RIGHT}, 1);
        if (ours) press(&m, (const int[]){KEY_DOWN, KEY_DOWN, KEY_DOWN}, 3);
        ui_scope_draw(&view, &m);
        save(argv[1], ours ? "menu-display-ours" : "menu-display");
        if (!ours) continue;
        press(&m, (const int[]){KEY_DOWN, KEY_DOWN}, 2);
        ui_scope_draw(&view, &m);
        save(argv[1], "menu-display-interpolation");
        press(&m, (const int[]){KEY_DOWN}, 1);
        ui_scope_draw(&view, &m);
        save(argv[1], "menu-display-thin");
    }
    ui_disp_offer(false);
    ui_acq_offer(false, false, false);
    store[UI_ACQ_MODE & 0xFF] = 0;

    // Our gateware's trigger kinds: the Trigger page of a pulse width and of the Nth edge; each kind's glyph in the
    // top bar, and the second level's hollow marker for runt, window and slope (2 div below the first)
    store[UI_TRIG_TLOW & 0xFF] = 1000;
    store[UI_TRIG_TUP & 0xFF] = 10000;
    store[UI_TRIG_NTH & 0xFF] = 2;
    store[UI_TRIG_LEVEL2 & 0xFF] = -1520;
    store[UI_TRIG_KIND & 0xFF] = 1;
    ui_trig_rows(true, 1);
    ui_menu_open(&m, &ui_settings_menu, &ops);
    press(&m, (const int[]){KEY_DOWN, KEY_DOWN, KEY_RIGHT, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN}, 8);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger-pulse");
    store[UI_TRIG_TLOW & 0xFF] = 1000000000;  // Lower's editor at its top, 1 s: ten digits
    press(&m, (const int[]){KEY_RIGHT}, 1);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger-edit-1s");
    press(&m, (const int[]){KEY_BACK}, 1);
    store[UI_TRIG_TLOW & 0xFF] = 1000;
    store[UI_TRIG_KIND & 0xFF] = 6;
    ui_trig_rows(true, 6);
    ui_menu_open(&m, &ui_settings_menu, &ops);
    press(&m, (const int[]){KEY_DOWN, KEY_DOWN, KEY_RIGHT}, 3);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger-nth");
    // UART: its rows with a value in hex, that value's editor, and a burst on a character
    ui_serial_offer(true, true);
    store[UI_TRIG_KIND & 0xFF] = 7;
    store[UI_SER_EVENT & 0xFF] = 2;
    store[UI_SER_VALUE & 0xFF] = 0x41;
    store[UI_SER_IDLE & 0xFF] = 1000;
    ui_trig_rows(true, 7);
    ui_menu_open(&m, &ui_settings_menu, &ops);
    press(&m, (const int[]){KEY_DOWN, KEY_DOWN, KEY_RIGHT, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN}, 7);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger-uart");
    press(&m, (const int[]){KEY_RIGHT, KEY_LEFT}, 2);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger-uart-value");
    // I2C: an address and a byte, the first rows and the value's editor; then any address and the last rows
    store[UI_TRIG_KIND & 0xFF] = 8;
    store[UI_I2C_SDA & 0xFF] = 0;
    store[UI_I2C_EVENT & 0xFF] = 4;
    store[UI_I2C_ADDR & 0xFF] = 0x50;
    store[UI_I2C_DIR & 0xFF] = 1;
    store[UI_I2C_QUAL & 0xFF] = 1;
    store[UI_I2C_DATA & 0xFF] = 0x3C;
    store[UI_I2C_BYTE & 0xFF] = 2;
    store[UI_I2C_ACK & 0xFF] = 0;
    view.trig_kind = 8;
    ui_trig_rows(true, 8);
    ui_menu_open(&m, &ui_settings_menu, &ops);
    press(&m, (const int[]){KEY_DOWN, KEY_DOWN, KEY_RIGHT, KEY_DOWN, KEY_DOWN, KEY_DOWN}, 6);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger-i2c");
    press(&m, (const int[]){KEY_RIGHT, KEY_LEFT}, 2);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger-i2c-address");
    press(&m, (const int[]){KEY_BACK, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN}, 8);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger-i2c-level");
    view.trig_kind = 0;
    ui_serial_offer(false, false);
    // Trigger out's page, and the generator's cycle as the source
    ui_trigout_offer(true);
    ui_trig_rows(true, 0);
    store[UI_TRGOUT & 0xFF] = 1;
    store[UI_TRGOUT_WIDTH & 0xFF] = 1000;
    store[UI_TRGOUT_LEVEL & 0xFF] = 2;
    store[UI_TRIG_SOURCE & 0xFF] = 2;
    ui_menu_open(&m, &ui_settings_menu, &ops);
    press(&m, (const int[]){KEY_DOWN, KEY_DOWN, KEY_RIGHT, KEY_UP}, 4);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger-out-row");
    press(&m, (const int[]){KEY_RIGHT}, 1);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-trigger-out");
    ui_trigout_offer(false);
    store[UI_TRIG_SOURCE & 0xFF] = 0;
    char was_level[sizeof view.trig_level];
    strcpy(was_level, view.trig_level);
    strcpy(view.trig_level, "Gen");
    view.trig_gen = true;
    ui_scope_draw(&view, 0);
    save(argv[1], "scope-trig-gen");
    view.trig_gen = false;
    strcpy(view.trig_level, was_level);
    ui_trig_rows(false, 0);
    store[UI_TRIG_KIND & 0xFF] = 0;
    static const char *const kinds[] = {"pulse", "runt", "window", "slope", "timeout", "nth", "uart"};
    for (unsigned k = 1; k <= 7; k++) {
        char name[32] = "scope-trig-";
        strcat(name, kinds[k - 1]);
        view.trig_kind = (uint8_t)k;
        view.trig_two = k >= 2 && k <= 4;
        view.trig_y2 = (int16_t)(view.trig_y - 50);
        view.trig_edge = k == 2;  // a negative runt: the glyph upside down
        scope_screen();
        save(argv[1], name);
        if (k != 2) continue;
        view.trig_edge = 2;
        scope_screen();
        save(argv[1], "scope-trig-runt-either");
    }
    strcpy(was_level, view.trig_level);
    strcpy(view.trig_level, "No parity");  // the widest of its words
    scope_screen();
    save(argv[1], "scope-trig-uart-none");
    strcpy(view.trig_level, was_level);
    view.trig_kind = 0, view.trig_two = false, view.trig_y2 = 0;
    view.trig_edge = 2;
    scope_screen();
    save(argv[1], "scope-trig-either");
    view.trig_edge = 0;

    ui_menu_open(&m, &ui_gen_menu, &ops);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-gen");

    ui_menu_open(&m, &ui_analyze_menu, &ops);  // F4 with the cursors off
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-analyze");

    ui_scope_ref_reader(ref_points);
    view.refs = 0x05;  // R1 and R3
    for (int n = 0; n < UI_SCOPE_REFS; n++) view.ref_gain[n] = 1.0f;
    scope_screen();
    save(argv[1], "scope-refs");
    view.ref_gain[0] = 2.0f, view.ref_from[0] = 25, view.ref_to[0] = -25;  // R1 taken at 1 V/div, +1 div; now 500 mV, -1 div
    scope_screen();
    save(argv[1], "scope-refs-follow");
    view.ref_gain[0] = 1.0f, view.ref_from[0] = view.ref_to[0] = 0;
    ui_menu_open(&m, &ui_reference_menu, &ops);
    store[UI_REF_SHOW1] = 2, store[UI_REF_SHOW1 + 2] = 1;  // R1 Follow, R3 Fixed
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-reference");
    view.refs = 0;

    // CH2 off, stopped, generator on, the slowest timebase
    strcpy(view.timebase, "10s");
    ui_scope_scale_value(view.key_value[0], sizeof view.key_value[0], "1V", "10s");
    view.ch[1].on = false;
    view.running = false;
    view.state = "STOP";
    view.gen = true;
    scope_screen();
    save(argv[1], "scope-stopped");
    mock_view();

    view.cards = false;  // as scope_ui.c: no cards under a message or progress box
    view.msg_title = "Restore defaults?";  // as scope_ui.c fills it for System > Restore defaults
    view.msg_text = "All settings go back to their\nfactory values; the generator\noutput turns off.";
    view.msg_confirm = true;
    scope_screen();
    save(argv[1], "dialog");
    view.msg_title = view.msg_text = 0;
    view.msg_confirm = false;

    // Self calibration: the prompt with its cards, the progress box, and the results (scope_ui.c's text, by hand)
    static const ui_key_t sc_keys[4] = {{"Start", "Zero", 0, true}, {"Skip", "Step 1", 0, true}, {0}, {"Back", "Quit", 0, true}};
    view.msg_title = "Self calibration 1/2";
    view.msg_text = "Disconnect both inputs (or\nput each probe tip on its\nground). Nothing may drive\nthem.";
    view.msg_keys = sc_keys;
    scope_screen();
    save(argv[1], "selfcal-prompt");
    view.msg_title = view.msg_text = 0;
    view.msg_keys = 0;
    strcpy(view.prog_title, "Zero offset 4/10");
    view.prog_hint = "Back cancels";
    view.progress = 380;
    scope_screen();
    save(argv[1], "selfcal-progress");
    view.prog_title[0] = 0;

    // System > FPGA image: the choice, the question, the writing, the result (gateware_ui.c's text, by hand)
    static const ui_key_t fp_choice[4] = {{"Install", "FreeHDS", 0, true}, {"Restore", "Stock", 0, true}, {0}, {"Dialog", "Cancel", 0, true}};
    static const ui_key_t fp_install[4] = {{"FPGA", "Install", UI_RED, true}, {0}, {0}, {"Dialog", "Cancel", 0, true}};
    view.msg_title = "FPGA image";
    view.msg_text = "Running: stock\nStored image: FreeHDS 8D942482";
    view.msg_keys = fp_choice;
    scope_screen();
    save(argv[1], "fpga-choice");
    view.msg_text = "Running: stock\nStored image: none. Send one\nfrom a computer first\n(tools/oscupdate.py fpga.bin).";
    scope_screen();
    save(argv[1], "fpga-none");
    view.msg_title = "Install FreeHDS's image?";
    view.msg_text = "It takes a minute or two. Leave\nthe scope on until it is done.\nStock's image is kept, and runs\nif the new one can't. The first\ntime, putting it back is tested.";
    view.msg_keys = fp_install;
    scope_screen();
    save(argv[1], "fpga-ask");
    static const ui_key_t fp_stock[4] = {{"FPGA", "Restore", UI_RED, true}, {0}, {0}, {"Dialog", "Cancel", 0, true}};
    view.msg_keys = fp_stock;
    view.msg_title = "Put stock's image back?";
    view.msg_text = "It takes a minute or two. Leave\nthe scope on until it is done.\nThen it stays until you install\nagain or send a newer image.";
    scope_screen();
    save(argv[1], "fpga-stock");
    view.msg_title = "FPGA image failed";
    view.msg_text = "Stored image bad: send again";
    view.msg_keys = 0;
    scope_screen();
    save(argv[1], "fpga-failed");
    view.msg_title = view.msg_text = 0;
    strcpy(view.prog_title, "Writing the FPGA image");
    view.prog_hint = "Leave the scope on";
    view.progress = 380;
    scope_screen();
    save(argv[1], "fpga-progress");
    view.prog_title[0] = 0;
    view.msg_title = "Trim results";
    view.msg_text = "Range\tCH1mV\tCH2mV\t5A\tdB\n"
                    "10mV\t-2.8\t-2.8\t12\t-62.1\n"
                    "20mV\t-3.2\t-3.4\t13\t-64.0\n"
                    "50mV\t-1.9\t-2.6\t13\t-66.3\n"
                    "100mV\t-3.4\t-5.0\t12\t-63.8\n"
                    "200mV\t-4.5\t-6.9\t14\t-65.0\n"
                    "500mV\t-11.0\t-28.0\t10\t-60.2\n"
                    "1V\t0.6\t4.6\t8\t-58.7\n"
                    "2V\t3.4\t21.7\t24*\t-47.5\n"
                    "5V\t10.0\t65.0\t24c\t--\n"
                    "10V\t20.0\t100.0\t24c\t--";  // as selfcal_ui.c: tab-separated cells
    scope_screen();
    save(argv[1], "selfcal-results");
    view.msg_title = view.msg_text = 0;
    view.cards = true;

    strcpy(view.toast, "Position: Run first");
    scope_screen();
    save(argv[1], "toast");
    const char *state = view.state;  // a Stop waiting for an armed capture (ours): WAIT and why
    view.state = "WAIT";
    strcpy(view.toast, "Waiting for trigger: Stop again to end");
    scope_screen();
    save(argv[1], "toast-stop-wait");
    view.state = state;
    strcpy(view.toast, "Position: Run first");  // the screens below as before

    // The loader's screens, and the power-off box beside the update box: one progress design
    ui_loader_view_t lv = {.state = UI_LOADER_IDLE, .version = "loader V5 slot A", .why = "key held at power-on",
                           .can_start = true};
    ui_loader_screen(&lv);
    save(argv[1], "loader-idle");
    lv.can_start = false;
    lv.why = "no committed image";
    ui_loader_screen(&lv);
    save(argv[1], "loader-idle-no-image");
    lv.state = UI_LOADER_RECEIVING;
    lv.received = 61440;
    lv.length = 140924;
    ui_loader_screen(&lv);
    save(argv[1], "loader-updating");
    lv.state = UI_LOADER_DONE;
    ui_loader_screen(&lv);
    save(argv[1], "loader-done");
    lv.state = UI_LOADER_FAILED;
    lv.detail = "CRC mismatch after writing";
    ui_loader_screen(&lv);
    save(argv[1], "loader-failed");
    gfx_clear(UI_BG);
    ui_progress_box("Hold to power off", 430, "release to cancel");
    save(argv[1], "power-off-box");

    view.battery = 8;  // below the warning threshold: red icon, the one-time toast
    view.battery_low = true;
    strcpy(view.toast, "Battery low");
    scope_screen();
    save(argv[1], "scope-battery-low");
    view.battery = -1;
    view.battery_low = false;
    view.toast[0] = 0;

    ui_menu_open(&m, &ui_settings_menu, &ops);  // System page: Dim after, Auto off, Restore defaults
    static const int to_sys[] = {KEY_UP, KEY_RIGHT, KEY_DOWN, KEY_DOWN};
    store[UI_SYS_DIM] = 1;
    store[UI_SYS_AUTOOFF] = 2;
    press(&m, to_sys, 4);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-system");

    // Decode strip: UART at 9600 baud, "Hi" frames of 26 columns repeating, one framing error; a clipped frame
    strcpy(view.decode, "UART 9600");
    view.dec_colour = UI_CH1;
    for (int i = 0; i < 9; i++) {
        ui_dec_label_t *l = &view.labels[view.nlabels++];
        l->x0 = (int16_t)(8 + i * 33);
        l->x1 = (int16_t)(l->x0 + 25 > 299 ? 299 : l->x0 + 25);
        strcpy(l->text, i % 2 ? "69" : "48");
        l->error = i == 5;
    }
    scope_screen();
    save(argv[1], "scope-decode");
    static const char *const ascii[] = {"H", "i", "!", "0D", "0A", "W", "g", "20", "~"};  // Format ASCII
    for (int i = 0; i < 9; i++) strcpy(view.labels[i].text, ascii[i]);
    scope_screen();
    save(argv[1], "scope-decode-ascii");
    strcpy(view.decode, "RS-232 115200");  // the longest tag a protocol with a baud gives
    scope_screen();
    save(argv[1], "scope-decode-rs232");
    view.nlabels = 0;  // three wide frames, the first from the screen's edge: drawn from the tag's end on
    for (int i = 0; i < 3; i++) {
        ui_dec_label_t *l = &view.labels[view.nlabels++];
        *l = (ui_dec_label_t){(int16_t)(i ? 40 + i * 90 : 0), (int16_t)(i < 2 ? 125 + i * 90 : 299), "48", false};
    }
    scope_screen();
    save(argv[1], "scope-decode-cut");
    static const char *const can_labels[] = {"ID1ABCDEF0", "48", "69", "CK1A2B"};  // the longest ID a label holds
    strcpy(view.decode, "CAN 500k");
    view.nlabels = 0;
    for (int i = 0, x = 85; i < 4; i++) {  // clear of the tag
        ui_dec_label_t *l = &view.labels[view.nlabels++];
        int w = i == 0 ? 90 : i == 3 ? 50 : 32;
        l->x0 = (int16_t)x;
        l->x1 = (int16_t)(x + w);
        strcpy(l->text, can_labels[i]);
        l->error = i == 3;
        x += w + 6;
    }
    scope_screen();
    save(argv[1], "scope-decode-can");
    strcpy(view.decode, "CAN 500k inv");  // read the other way round; the frames clear of it
    for (int i = 0; i < 4; i++) {
        view.labels[i].x0 = (int16_t)(view.labels[i].x0 + 5);
        view.labels[i].x1 = (int16_t)(view.labels[i].x1 + 5);
    }
    scope_screen();
    save(argv[1], "scope-decode-can-inv");

    strcpy(view.decode, "I2C no signal");  // nothing decoded: the tag alone
    view.nlabels = 0;
    scope_screen();
    save(argv[1], "scope-decode-none");

    // Decode table: "Hello" and more at 9600 baud from the trigger in us, rows 21-34 of 120, one framing error
    strcpy(view.decode, "UART 9600");
    view.dec_table = true;
    view.dec_unit = "us";
    strcpy(view.dec_count, "21-34 of 120");
    for (int i = 0; i < UI_DEC_ROWS; i++) {
        ui_dec_row_t *r = &view.dec_rows[view.dec_nrows++];
        static const char text[] = "Hello, world!\n";
        char ch = text[i];
        snprintf(r->num, sizeof r->num, "%d", 21 + i);
        snprintf(r->time, sizeof r->time, "%d.%02d", -2000 + i * 1041 / 1, (i * 67) % 100);
        snprintf(r->data, sizeof r->data, "%02X%s", (unsigned char)ch, i == 9 ? "!" : "");
        r->ascii = ch >= 0x20 ? ch : '.';
        r->error = i == 9;
    }
    scope_screen();
    save(argv[1], "scope-decode-table");
    // The longest texts a row holds (test_decode_scpi's table cell): a 29-bit remote ID marked twice, CRC-21, WS2812
    static const char *const long_rows[] = {"ID1ABCDEF0R!?", "FD1ABCDEF0", "CK1ABCDE-!?", "255:FF8000?!", "X0C.01:1!"};
    strcpy(view.decode, "CAN 500k");
    strcpy(view.dec_count, "1-5 of 5");
    view.dec_nrows = 0;
    for (int i = 0; i < 5; i++) {
        ui_dec_row_t *r = &view.dec_rows[view.dec_nrows++];
        snprintf(r->num, sizeof r->num, "%d", 1 + i);
        snprintf(r->time, sizeof r->time, "%d.%02d", -12 + i * 37, (i * 41) % 100);
        snprintf(r->data, sizeof r->data, "%s", long_rows[i]);
        r->ascii = 0;
        r->error = i == 0 || i == 2;
    }
    scope_screen();
    save(argv[1], "scope-decode-table-long");
    view.dec_table = false;
    mock_view();

    // Cursors (Display > Cursors) at 1 ms/div on CH1 (1 V/div, +2 div), cursor 1 selected; then both, CH2 at 10X
    view.cursors = true;
    view.key_sel = 4;  // Analyze has the arrows: the F4 card shows the line
    strcpy(view.key_value[3], "T1");
    view.key_title[3] = "Cursor";  // as scope_ui.c titles F4 with the cursors on
    view.key_colour[3] = UI_PINK;
    view.cur_ch = 1;
    view.cur_x[0] = 75;
    view.cur_x[1] = 175;
    view.cur_y[0] = 95;
    view.cur_y[1] = 5;
    view.cur_s_per_col = 1e-3f / 25;
    view.cur_v_per_count = 0.04f;
    scope_screen();
    save(argv[1], "scope-cursors");
    view.cur_sel = 1;  // T2's time instead, from a trigger 2 div left of the centre
    view.trig_x = -50, view.cur_trig_x = -50;
    strcpy(view.key_value[3], "T2");
    scope_screen();
    save(argv[1], "scope-cursors-t2");
    view.trig_hidden = true;  // rolling
    scope_screen();
    save(argv[1], "scope-cursors-roll");
    view.trig_hidden = false;
    view.cur_x[0] = 299, view.cur_x[1] = 0;  // the widest texts
    view.cur_y[0] = -100, view.cur_y[1] = 100;
    view.cur_trig_x = 400;
    view.cur_s_per_col = 88.8e-9f, view.cur_v_per_count = 0.4e-3f;
    scope_screen();
    save(argv[1], "scope-cursors-wide");
    view.cur_x[0] = 75, view.cur_x[1] = 175;
    view.cur_y[0] = 95, view.cur_y[1] = 5;
    view.cur_s_per_col = 1e-3f / 25, view.cur_v_per_count = 0.04f;
    view.trig_x = 0, view.cur_trig_x = 0;
    view.cur_sel = 2;
    strcpy(view.key_value[3], "T1+2");
    view.key_title[3] = "Cursor";  // as scope_ui.c titles F4 with the cursors on
    view.cur_ch = 2;
    view.cur_y[0] = -20;
    view.cur_y[1] = -60;
    view.cur_v_per_count = 0.2f;  // 500 mV/div at the BNC, 10X: 5 V/div
    view.ch[1].probe = "10X";
    strcpy(view.ch[1].vdiv, "5V");
    select_ch2();
    ui_scope_scale_value(view.key_value[0], sizeof view.key_value[0], "1V", "1ms");
    strcpy(view.key_value[1], "DC 10X");
    view.readouts = false;
    strcpy(view.toast, "Cursor T1+2: L/R");
    scope_screen();
    save(argv[1], "scope-cursors-both");
    view.readouts = true;  // cursor 2 under the panel: its tag stays above it; CH2 at -3.8 div, its marker over the keys
    view.toast[0] = 0;
    view.cur_x[1] = 250;
    int pos2 = view.ch[1].pos, ty = view.trig_y;
    view.ch[1].pos = -95;
    view.trig_y = -98;
    scope_screen();
    save(argv[1], "scope-cursors-panel");
    view.ch[1].pos = pos2;
    view.trig_y = ty;
    view.cur_x[1] = 175;
    view.cur_axis = 1;  // F4 stepped to the voltage lines: V1 solid, the time lines dotted
    view.cur_sel = 0;
    view.cur_ch = 1;
    view.cur_y[0] = 95;
    view.cur_y[1] = 5;
    view.cur_v_per_count = 0.04f;
    strcpy(view.key_value[3], "V1");
    view.key_title[3] = "Cursor";  // as scope_ui.c titles F4 with the cursors on
    strcpy(view.toast, "Cursor V1: Up/Dn");
    view.ch[1].probe = "1X";
    strcpy(view.ch[1].vdiv, "500mV");
    view.key_title[0] = "Scale CH1";
    ui_scope_scale_value(view.key_value[0], sizeof view.key_value[0], "1V", "1ms");
    strcpy(view.key_value[1], "DC 1X");
    view.key_colour[0] = view.key_colour[1] = UI_CH1;
    scope_screen();
    save(argv[1], "scope-cursors-voltage");
    mock_view();

    // Auto Setup running: the progress box, the power-off box's bar
    view.cards = false;
    strcpy(view.prog_title, "Auto Setup");
    view.prog_hint = "AUTO or Back cancels";
    view.progress = 420;
    scope_screen();
    save(argv[1], "scope-autoset");
    mock_view();

    // F1-F3 modes (the selected card is drawn lit; its value is the selected channel's)
    view.key_sel = 1;
    strcpy(view.toast, "CH1 scale: Up/Dn V, L/R time");
    scope_screen();
    save(argv[1], "scope-key-scale");
    select_ch2();  // F1 again: Up/Down moves CH2
    strcpy(view.toast, "CH2 500mV");
    scope_screen();
    save(argv[1], "scope-key-scale-ch2");
    mock_view();
    view.key_sel = 2;
    strcpy(view.toast, "CH1 pos 2.00div");
    scope_screen();
    save(argv[1], "scope-key-pos");
    mock_view();
    view.key_sel = 3;  // F3 again: the sweep, told by the toast
    view.toast[0] = 0;  // the sweep shows on F3: no toast
    scope_screen();
    save(argv[1], "scope-key-trig");
    // Cursors drawn, F1 taken the arrows back
    view.cursors = true;
    view.cur_ch = 1;
    view.cur_x[0] = 75;
    view.cur_x[1] = 175;
    view.cur_y[0] = 95;
    view.cur_y[1] = 5;
    view.cur_s_per_col = 1e-3f / 25;
    view.cur_v_per_count = 0.04f;
    view.key_sel = 1;
    strcpy(view.key_value[3], "T1");
    view.key_title[3] = "Cursor";  // as scope_ui.c titles F4 with the cursors on
    view.key_colour[3] = UI_PINK;
    view.toast[0] = 0;
    scope_screen();
    save(argv[1], "scope-key-cursors-off-focus");
    mock_view();

    // Horizontal position: +2 div (the marker 50 px left of the centre); off the grid; rolling
    view.trig_x = -50;
    view.map_start = 4000 - (150 - 50) * 20;  // the record map's window follows: 20 samples a column at 1 ms/div
    view.key_sel = 2;
    strcpy(view.toast, "Trig point 2.00div");
    scope_screen();
    save(argv[1], "scope-hpos");
    view.trig_x = 180;  // 7.2 div right of the centre: the grid ends at 6
    view.map_start = 4000 - (150 + 180) * 20;
    strcpy(view.toast, "Trig point at Run -7.20div, limit");
    scope_screen();
    save(argv[1], "scope-hpos-right");
    view.trig_x = -400;
    view.map_start = 4000 - (150 - 400) * 20;
    view.toast[0] = 0;
    scope_screen();
    save(argv[1], "scope-hpos-left");
    view.trig_hidden = true;  // rolling: no record map
    view.map_len = 0;
    strcpy(view.rate, "5kS/s");
    scope_screen();
    save(argv[1], "scope-hpos-roll");
    mock_view();

    ui_menu_open(&m, &ui_settings_menu, &ops);
    store[UI_TB_POS] = 200;
    press(&m, (const int[]){KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_RIGHT, KEY_DOWN}, 5);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-timebase-pos");
    store[UI_TB_TREF] = 0;
    press(&m, (const int[]){KEY_DOWN}, 1);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-timebase-trigpoint");

    ui_menu_open(&m, &ui_ch1_menu, &ops);  // probe 10X: V/div named at the tip
    store[UI_CH1_VDIV] = 6 + 3;
    store[UI_CH1_POS] = 200;
    press(&m, (const int[]){KEY_DOWN, KEY_DOWN}, 2);  // V/div, Coupling, Probe
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-ch1-probe");

    store[UI_CH1_VDIV] = 9 + 9;  // 1000X: 10 V/div at the BNC is 10 kV/div at the tip, the footer cell names both
    store[UI_CH1_PROBE] = 3;
    view.ch[0].probe = "1000X";
    strcpy(view.ch[0].vdiv, "10kV");
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-ch1-probe-1000x");

    store[UI_CH1_PROBE] = 1, store[UI_CH1_FINE] = 1;  // our gateware's Fine, the page's last row
    vdiv_text = "88.8mV";
    ui_menu_open(&m, &ui_ch1_menu, &ops);
    press(&m, (const int[]){KEY_UP}, 1);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-ch1-fine");
    vdiv_text = NULL, store[UI_CH1_FINE] = 0;
    m.depth = 0;
    view.cards = true;
    ui_scope_scale_value(view.key_value[0], sizeof view.key_value[0], "88.8mV", "8.88" UI_MICRO "s");
    ui_scope_draw(&view, &m);
    save(argv[1], "scale-card-fine");
    scope_screen();
    save(argv[1], "scope-probe-1000x");
    view.ch[0].coupling = "GND";  // the widest footer cell: 10kV GND 1000X; CH2 on AC
    view.ch[1].coupling = "AC";
    scope_screen();
    save(argv[1], "scope-coupling-gnd");
    view.ch[0].coupling = "DC";
    view.ch[1].coupling = "DC";
    strcpy(view.meas_value[0], "~250.0 Hz");  // the counter and the screen's period disagree: `~` before the frequency
    scope_screen();
    save(argv[1], "scope-freq-unsure");
    view.meas_name[2] = "Counter";  // the gate counter at 5 digits, and Duty (2026-12-01)
    strcpy(view.meas_value[2], "25.000 MHz");
    view.meas_name[3] = "Duty";
    strcpy(view.meas_value[3], "37.5 %");
    scope_screen();
    save(argv[1], "scope-counter-duty");
    {  // the widest values, a space before each unit (2026-12-02)
        static const char *const mn[] = {"Freq", "Pk-pk", "Counter", "Rise", "Mean", "Duty"};
        static const char *const mv6[] = {"~999.9 kHz", ">20.00 V", "25.000 MHz", "12.34 ns", "-1.234 mV", "37.5 %"};
        for (int i = 0; i < 6; i++) {
            view.meas_name[i] = mn[i];
            strcpy(view.meas_value[i], mv6[i]);
        }
        view.nmeas = 6;
        scope_screen();
        save(argv[1], "scope-meas-widest");
        static const char *const n4[] = {"Freq", "Pk-pk", "Max", "Min"};  // Source Both: CH1 and CH2 panels
        static const char *const v1[] = {"250.0 Hz", "3.600 V", "1.800 V", "-1.800 V"};
        static const char *const v2[] = {"1.0000 kHz", "3.360 V", "3.360 V", "0.000 V"};
        for (int i = 0; i < 4; i++) {
            view.meas_name[i] = n4[i];
            strcpy(view.meas_value[i], v1[i]);
            strcpy(view.meas_value2[i], v2[i]);
        }
        view.nmeas = 4;
        view.meas_both = true;
        scope_screen();
        save(argv[1], "scope-meas-both");
        view.meas_both = false;
    }
    view.meas_record = true;  // Measure > Span = Record on a stopped scope
    scope_screen();
    save(argv[1], "scope-span-record");
    view.meas_record = false;

    ui_menu_open(&m, &ui_settings_menu, &ops);
    static const int to_dec[] = {KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_RIGHT};
    store[UI_DEC_PROTO] = 1;
    press(&m, to_dec, 7);
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-decode");
    store[UI_DEC_PROTO] = 4;  // RS-232: the longest protocol name
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-decode-rs232");
    store[UI_DEC_PROTO] = 5;  // RS-485 on CH1 - CH2: Input shown, Source hidden
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-decode-rs485");
    store[UI_DEC_INPUT & 0xFF] = 1;  // a receiver's pin: Source back
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-decode-rs485-rx");
    store[UI_DEC_INPUT & 0xFF] = 0;
    store[UI_DEC_PROTO] = 7;  // CAN on CH1 - CH2: Input, Bit rate instead of Baud
    store[UI_DEC_BITRATE & 0xFF] = 7;
    ui_scope_draw(&view, &m);
    save(argv[1], "menu-decode-can");
    store[UI_DEC_BITRATE & 0xFF] = 0;
    store[UI_DEC_PROTO] = 1;

    meter_screens(argv[1]);
    state_rows(argv[1]);
    stats_rows(argv[1]);
    gen_screens(argv[1]);

    full_screens(argv[1]);

    palette_screen();
    save(argv[1], "palette");
    printf("colour runs of the fullest screens (the FPGA holds %d a frame):\n", LCD_RUNS_MAX);
    for (unsigned i = 0; i < sizeof fullest / sizeof fullest[0]; i++) printf("  %-28s %5d\n", fullest[i].name, fullest[i].runs);
    return over ? 1 : 0;
}
