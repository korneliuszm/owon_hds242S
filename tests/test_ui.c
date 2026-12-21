// Host tests for the UI toolkit: pixel layout, clipping, text width, dirty rows, menu and number editor keys.
#include <stdio.h>
#include <string.h>

#include "gen.h"
#include "genwave.h"
#include "keys.h"
#include "timebase.h"
#include "ui/fonts.h"
#include "ui/gen_screen.h"
#include "ui/loader_screen.h"
#include "ui/gfx.h"
#include "ui/menu.h"
#include "ui/menu_scope.h"
#include "ui/meter_screen.h"
#include "ui/scope_screen.h"
#include "ui/widgets.h"

static int failures;
#define CHECK(c, ...) /* the optional text after the condition only documents it */ \
    do {                                                               \
        if (!(c)) {                                                    \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            failures++;                                                \
        }                                                              \
    } while (0)

static uint8_t frame[GFX_FRAME_BYTES + 16];  // guard bytes after the frame

static int count(uint8_t c) {
    int n = 0;
    for (int y = 0; y < GFX_H; y++) {
        for (int x = 0; x < GFX_W; x++) {
            n += gfx_get(x, y) == c;
        }
    }
    return n;
}

static void test_layout(void) {
    gfx_clear(0);
    gfx_pixel(0, 0, 0xA);
    gfx_pixel(1, 0, 0x5);
    gfx_pixel(3, 1, 0xC);
    CHECK(frame[0] == 0xA5);  // even column in the high nibble
    CHECK(frame[GFX_W / 2 + 1] == 0x0C);
    CHECK(gfx_get(0, 0) == 0xA && gfx_get(1, 0) == 0x5 && gfx_get(3, 1) == 0xC);
    gfx_pixel(0, 0, 0x13);  // only the low nibble counts
    CHECK(gfx_get(0, 0) == 3);
}

// The FPGA colours its trace and grid from C2 and C7 (fpgashot of image 3): those must stay stock's
static void test_battery_icon(void) {
    gfx_init(frame);
    gfx_clear(0);
    ui_battery(10, 10, 50, false, false);
    CHECK(count(UI_WHITE) == 0);  // no bolt: the icon uses the text colour for its frame only
    gfx_clear(0);
    ui_battery(10, 10, 50, false, true);
    int white = 0;
    for (int y = 10; y < 19; y++) {
        for (int x = 10; x < 27; x++) white += gfx_get(x, y) == UI_WHITE;
    }
    CHECK(white == 11 && count(UI_WHITE) == 11);  // the bolt's 11 pixels, inside the icon's 11x5 interior
    gfx_clear(0);
    ui_battery(10, 10, -1, false, true);  // unknown level: no bolt
    CHECK(count(UI_WHITE) == 0);
}

static void test_palette(void) {
    CHECK(gfx_rgb565(UI_CH1) == 0xFF20 && UI_CH1 == 5);    // C2
    CHECK(gfx_rgb565(UI_CH2) == 0x6E3E && UI_CH2 == 6);    // C3
    CHECK(gfx_rgb565(UI_FRAME) == 0x4A69 && UI_FRAME == 10);  // C7
    CHECK(gfx_rgb565(UI_WHITE) == 0xFFFF && gfx_rgb565(UI_BLACK) == 0 && gfx_rgb565(UI_PINK) == 0xF396);
}

static void test_fill_edges(void) {
    // Odd and even starts and ends, against plotting pixel by pixel
    for (int x = 0; x < 6; x++) {
        for (int w = 0; w < 7; w++) {
            gfx_clear(0);
            gfx_fill(x, 5, w, 2, 7);
            int ok = 1;
            for (int i = 0; i < 16; i++) {
                ok &= gfx_get(i, 5) == ((i >= x && i < x + w) ? 7 : 0);
                ok &= gfx_get(i, 4) == 0 && gfx_get(i, 7) == 0;
            }
            CHECK(ok);
        }
    }
}

// gfx_hdots (step 2 writes by words) against gfx_pixel: both parities, short and long runs, clips ending odd and even
static void test_hdots_reference(void) {
    static const int x1s[] = {GFX_W - 1, 300, 301, 40, 41};
    for (unsigned ci = 0; ci < sizeof x1s / sizeof x1s[0]; ci++) {
        for (int step = 1; step <= 4; step++) {
            for (int x = -3; x < GFX_W; x += x > 24 && x < 290 ? 53 : 1) {
                for (int w = 0; w <= 24 || w == 299 || w == 300; w = w < 24 ? w + 1 : w == 24 ? 299 : w + 1) {
                    gfx_clear(0);
                    gfx_clip(3, 0, x1s[ci] - 2, GFX_H);
                    gfx_hdots(x, 7, w, step, 9);
                    int ok = 1;
                    for (int px = 0; px < GFX_W; px++) {
                        int want = px >= x && px < x + w && (px - x) % step == 0 && px >= 3 && px <= x1s[ci];
                        ok &= gfx_get(px, 7) == (want ? 9 : 0) && gfx_get(px, 6) == 0 && gfx_get(px, 8) == 0;
                    }
                    if (!ok) printf("hdots x %d w %d step %d clip end %d\n", x, w, step, x1s[ci]);
                    CHECK(ok);
                }
            }
        }
    }
    gfx_clip_reset();
}

static void test_clipping(void) {
    memset(frame + GFX_FRAME_BYTES, 0x55, 16);
    gfx_clear(0);
    gfx_fill(-50, -50, 1000, 1000, 4);  // whole screen, no overrun
    CHECK(count(4) == GFX_W * GFX_H);
    CHECK(frame[GFX_FRAME_BYTES] == 0x55 && frame[GFX_FRAME_BYTES + 15] == 0x55);
    gfx_clear(0);
    gfx_pixel(-1, 0, 5);
    gfx_pixel(GFX_W, 0, 5);
    gfx_pixel(0, GFX_H, 5);
    gfx_line(-100, -100, 400, 300, 5);
    gfx_hline(-10, 239, 20, 6);
    gfx_vline(319, -5, 10, 6);
    CHECK(count(6) == 10 + 5);  // hline x 0-9 on the last row, vline y 0-4
    CHECK(frame[GFX_FRAME_BYTES] == 0x55);

    gfx_clear(0);
    gfx_clip(10, 20, 30, 40);
    gfx_fill(0, 0, GFX_W, GFX_H, 3);
    CHECK(count(3) == 30 * 40);
    CHECK(gfx_get(10, 20) == 3 && gfx_get(39, 59) == 3 && gfx_get(9, 20) == 0 && gfx_get(40, 59) == 0);
    gfx_line(0, 0, 100, 100, 9);  // diagonal: only x 20-39 inside
    CHECK(count(9) == 20);
    gfx_text(0, 30, "WWWWWWWWWW", &font_medium, 8);
    for (int y = 0; y < GFX_H; y++) {
        CHECK(gfx_get(9, y) != 8 && gfx_get(40, y) != 8);
    }
    gfx_rect_t saved = gfx_clip_get();
    gfx_clip_reset();
    gfx_pixel(0, 0, 1);
    CHECK(gfx_get(0, 0) == 1);
    gfx_clip_set(saved);
    gfx_pixel(0, 0, 2);
    CHECK(gfx_get(0, 0) == 1);
    gfx_clip_reset();

    gfx_clear(0);  // text box cuts at its edges
    gfx_text_box(100, 100, 20, 13, "MMMMMMMM", &font_medium, 5, GFX_LEFT);
    for (int y = 0; y < GFX_H; y++) {
        CHECK(gfx_get(99, y) == 0 && gfx_get(120, y) == 0);
    }
    CHECK(count(5) > 0);
    CHECK(gfx_clip_get().x1 == GFX_W - 1);  // clip restored
}

static void test_text_width(void) {
    CHECK(gfx_text_width("", &font_fixed_small) == 0);
    CHECK(gfx_text_width("A", &font_fixed_small) == 6);
    CHECK(gfx_text_width("Hello", &font_fixed_small) == 30);
    CHECK(gfx_text_width("Hello", &font_fixed_medium) == 35);
    CHECK(gfx_text_width(UI_MICRO "s", &font_fixed_small) == 12);
    CHECK(gfx_text_width("\x7F", &font_fixed_small) == 6);  // unknown: a space's width
    // Proportional large font: digits 36 + 5 spacing, '.' 8 + 5, '-' 30, no spacing after the last glyph
    CHECK(gfx_text_width("8", &font_large) == 36);
    CHECK(gfx_text_width("88", &font_large) == 77);
    CHECK(gfx_text_width("1.5", &font_large) == 36 + 5 + 8 + 5 + 36);
    CHECK(gfx_text_width("-", &font_large) == 30);
    CHECK(gfx_text_scaled(0, 0, "ab", &font_fixed_small, 1, 2) == 24);
    int end = gfx_text(10, 10, "Hello", &font_fixed_small, 1);
    CHECK(end == 40);
    gfx_clear(0);
    gfx_text(0, 0, "1", &font_large, 7);
    CHECK(count(7) > 100);  // two segments
    gfx_clear(0);
    gfx_text(0, 0, " ", &font_large, 7);
    CHECK(count(7) == 0);
}

static void test_dirty(void) {
    int a, b;
    gfx_dirty_clear();
    CHECK(!gfx_dirty_span(&a, &b));
    gfx_fill(0, 30, 5, 3, 2);
    gfx_pixel(100, 200, 2);
    gfx_pixel(100, 300, 2);  // off screen: no mark
    CHECK(gfx_dirty_span(&a, &b) && a == 30 && b == 200);
    CHECK(gfx_row_dirty(31) && !gfx_row_dirty(33) && !gfx_row_dirty(199) && gfx_row_dirty(200));
    gfx_dirty_clear();
    gfx_clip(0, 0, 10, 10);
    gfx_fill(0, 50, 10, 10, 1);  // fully clipped: no mark
    CHECK(!gfx_dirty_span(0, 0));
    gfx_clip_reset();
    gfx_clear(0);
    CHECK(gfx_dirty_span(&a, &b) && a == 0 && b == GFX_H - 1);

    ui_scope_view_t v1, v2;  // the redraw check: equal views hash equal, any one-bit change differs
    memset(&v1, 0, sizeof v1);
    v2 = v1;
    uint64_t h = gfx_view_hash(&v1, sizeof v1);
    CHECK(gfx_view_hash(&v2, sizeof v2) == h);
    bool all_differ = true;
    for (size_t i = 0; i < sizeof v2; i++) {
        for (int bit = 0; bit < 8; bit++) {
            ((uint8_t *)&v2)[i] ^= (uint8_t)(1U << bit);
            if (gfx_view_hash(&v2, sizeof v2) == h) all_differ = false;
            ((uint8_t *)&v2)[i] ^= (uint8_t)(1U << bit);
        }
    }
    CHECK(all_differ);
}

static void test_fmt(void) {
    char b[16];
    CHECK(!strcmp(ui_fmt_fixed(b, 0, 0), "0"));
    CHECK(!strcmp(ui_fmt_fixed(b, -1234, 2), "-12.34"));
    CHECK(!strcmp(ui_fmt_fixed(b, 5, 3), "0.005"));
    CHECK(!strcmp(ui_fmt_fixed(b, -5, 1), "-0.5"));
    CHECK(!strcmp(ui_fmt_fixed(b, 2147483647, 0), "2147483647"));
    CHECK(!strcmp(ui_fmt_fixed(b, -2147483647 - 1, 0), "-2147483648"));
    char s[24];
    CHECK(!strcmp(ui_fmt_si(s, 0.48, "V"), "480.0mV"));
    CHECK(!strcmp(ui_fmt_si(s, 1.2346, "V"), "1.235V"));
    CHECK(!strcmp(ui_fmt_si(s, -0.64, "V"), "-640.0mV"));
    CHECK(!strcmp(ui_fmt_si(s, 999.4, "Hz"), "999.4Hz"));
    CHECK(!strcmp(ui_fmt_si(s, 12346, "Hz"), "12.35kHz"));
    CHECK(!strcmp(ui_fmt_si(s, 9.99996, "V"), "10.00V"));  // rounding carries into the next digit
    CHECK(!strcmp(ui_fmt_si(s, 999.96, "Hz"), "1.000kHz"));  // and into the next prefix
    CHECK(!strcmp(ui_fmt_si(s, 10000, "V"), "10.00kV") && !strcmp(ui_fmt_si(s, -40000, "V"), "-40.00kV"));  // 1000X probes
    CHECK(!strcmp(ui_fmt_si_short(s, 10000, "V"), "10kV") && !strcmp(ui_fmt_si_short(s, 2500, "V"), "2.5kV"));
    CHECK(!strcmp(ui_fmt_si(s, 2.5e-3, "s"), "2.500ms"));
    CHECK(!strcmp(ui_fmt_si(s, 1e-6, "s"), "1.000" UI_MICRO "s"));
    CHECK(!strcmp(ui_fmt_si(s, 4e-7, "s"), "400.0ns"));
    CHECK(!strcmp(ui_fmt_si(s, 125e6, "S/s"), "125.0MS/s"));
    CHECK(!strcmp(ui_fmt_si(s, 0, "V"), "0.000V"));
    CHECK(!strcmp(ui_fmt_si(s, 1e-16, 0), "0.000"));
    CHECK(!strcmp(ui_fmt_si_short(s, 500e3, "S/s"), "500kS/s"));
    CHECK(!strcmp(ui_fmt_si_short(s, 12.5e6, "S/s"), "12.5MS/s"));
    CHECK(!strcmp(ui_fmt_si_short(s, 1.25, "V"), "1.25V"));
    CHECK(!strcmp(ui_fmt_si_short(s, -0.48, "V"), "-480mV"));
    CHECK(!strcmp(ui_fmt_si_short(s, 0, "V"), "0V"));
    CHECK(!strcmp(ui_fmt_si_short(s, 1000, "Hz"), "1kHz"));
}

static void test_numedit(void) {
    ui_numedit_t e;
    // Trigger level 480 mV: one Down gave -520 mV when the cursor started on the volts digit
    ui_numedit_begin(&e, 480, -10000, 10000, 3, 5, "V");
    CHECK(e.cursor == 1);  // 10 mV, one below the leading digit
    CHECK(ui_numedit_key(&e, KEY_DOWN) == UI_EDIT_CHANGED && e.value == 470);
    CHECK(ui_numedit_key(&e, KEY_LEFT) == UI_EDIT_CHANGED && e.cursor == 2);  // Left: more significant
    CHECK(ui_numedit_key(&e, KEY_LEFT) == UI_EDIT_CHANGED && e.cursor == 3);
    CHECK(ui_numedit_key(&e, KEY_UP) == UI_EDIT_CHANGED && e.value == 1470);
    CHECK(ui_numedit_key(&e, KEY_RIGHT) == UI_EDIT_CHANGED && e.cursor == 2);  // Right: less significant
    ui_numedit_key(&e, KEY_DOWN);
    CHECK(e.value == 1370);
    for (int i = 0; i < 20; i++) {
        ui_numedit_key(&e, KEY_RIGHT);
    }
    CHECK(e.cursor == 0 && ui_numedit_key(&e, KEY_RIGHT) == UI_EDIT_NONE);
    ui_numedit_key(&e, KEY_UP);
    CHECK(e.value == 1371);
    for (int i = 0; i < 20; i++) {
        ui_numedit_key(&e, KEY_LEFT);
    }
    CHECK(e.cursor == 4 && ui_numedit_key(&e, KEY_LEFT) == UI_EDIT_NONE);
    for (int i = 0; i < 20; i++) {
        ui_numedit_key(&e, KEY_UP);
    }
    CHECK(e.value == 10000);  // clamped at max
    CHECK(ui_numedit_key(&e, KEY_UP) == UI_EDIT_NONE);
    ui_numedit_key(&e, KEY_F2);
    CHECK(e.value == -10000);
    CHECK(ui_numedit_key(&e, KEY_MODE) == UI_EDIT_NONE);
    CHECK(ui_numedit_key(&e, KEY_BACK) == UI_EDIT_CANCEL && e.value == 480);
    ui_numedit_begin(&e, 7, 1, 10, 0, 2, 0);
    ui_numedit_key(&e, KEY_F2);  // no sign: unchanged
    CHECK(e.value == 7);
    CHECK(ui_numedit_key(&e, KEY_F1) == UI_EDIT_DONE);
    // Start digit: from 0 two below the limits' leading digit; never past the digits the limits reach
    ui_numedit_begin(&e, 0, -2500, 2500, 3, 4, "V");
    CHECK(e.cursor == 1);  // 10 mV
    ui_numedit_begin(&e, 1000, 1, 10000000, 0, 8, "Hz");
    CHECK(e.cursor == 2);  // 100 Hz
    ui_numedit_begin(&e, 5, 1, 10, 0, 2, 0);
    CHECK(e.cursor == 0);
    for (int i = 0; i < 5; i++) {
        ui_numedit_key(&e, KEY_LEFT);
    }
    CHECK(e.cursor == 1);
    ui_numedit_begin(&e, 300, 0, 400, 0, 6, 0);
    for (int i = 0; i < 9; i++) {
        ui_numedit_key(&e, KEY_LEFT);
    }
    CHECK(e.cursor == 2);  // max 400: the thousands digit can't change anything
    ui_numedit_begin(&e, -2147483647 - 1, -2147483647 - 1, 2147483647, 0, 9, 0);
    CHECK(e.cursor == 8);

    // A quantum (the trigger level's count, 40 mV at 1 V/div): steps of at least 40, never below the 10 mV digit
    ui_numedit_begin(&e, 480, -40000000, 40000000, 3, 8, "V");
    ui_numedit_quantum(&e, 40);
    CHECK(e.cursor == 1);
    CHECK(ui_numedit_key(&e, KEY_UP) == UI_EDIT_CHANGED && e.value == 520);
    CHECK(ui_numedit_key(&e, KEY_RIGHT) == UI_EDIT_NONE && e.cursor == 1);
    ui_numedit_key(&e, KEY_LEFT);
    CHECK(ui_numedit_key(&e, KEY_DOWN) == UI_EDIT_CHANGED && e.value == 420);
    ui_numedit_begin(&e, 8, -40000000, 40000000, 3, 8, "V");  // 8 mV: the cursor starts on the 1 mV digit
    ui_numedit_quantum(&e, 400);
    CHECK(e.cursor == 2);
    CHECK(ui_numedit_key(&e, KEY_UP) == UI_EDIT_CHANGED && e.value == 408);
}

// Meter screen helpers: unit glyphs and the bar graph's share of the range
static void test_meter_screen(void) {
    char b[16];
    ui_meter_text(b, sizeof b, "kOHM");
    CHECK(!strcmp(b, "k" UI_OHM));
    ui_meter_text(b, sizeof b, "2M\xCE\xA9");
    CHECK(!strcmp(b, "2M" UI_OHM));
    ui_meter_text(b, sizeof b, "2.000 uF");
    CHECK(!strcmp(b, "2.000 " UI_MICRO "F"));
    ui_meter_text(b, 4, "200mV");
    CHECK(!strcmp(b, "200"));
    CHECK(ui_meter_permille(12.345, "20V") == 617);
    CHECK(ui_meter_permille(-0.1, "200mV") == 500);
    CHECK(ui_meter_permille(1500, "2k\xCE\xA9") == 750);
    CHECK(ui_meter_permille(5e-6, "20uF") == 250);
    CHECK(ui_meter_permille(30, "10A") == 1000);
    CHECK(ui_meter_permille(0.5, " ") == -1 && ui_meter_permille(0.5, 0) == -1);
    CHECK(ui_meter_permille(__builtin_nan(""), "2V") == -1);

    ui_meter_view_t v;
    memset(&v, 0, sizeof v);
    v.current = true;
    v.key_sel = -1;
    memset(frame + GFX_FRAME_BYTES, 0x55, 16);
    ui_meter_draw(&v);
    CHECK(frame[GFX_FRAME_BYTES] == 0x55);
    CHECK(count(UI_CLEAR) == 0);       // nothing shows the FPGA layer
    CHECK(gfx_get(GFX_W - 1, 10) == UI_RED);  // current: the status bar red across the screen
    int text = count(UI_TEXT), red = count(UI_RED);
    v.jack = "A jack";  // the jack to use, in the state row after CURRENT
    memset(frame + GFX_FRAME_BYTES, 0x55, 16);
    ui_meter_draw(&v);
    CHECK(frame[GFX_FRAME_BYTES] == 0x55 && count(UI_TEXT) > text + 40 && count(UI_RED) == red);
    v.jack = 0;
    ui_meter_draw(&v);
    CHECK(count(UI_TEXT) == text);
    v.current = false;
    ui_meter_draw(&v);
    CHECK(count(UI_RED) == 0);
    // Auto hold in the status bar: muted text while armed, a red tag while holding (as the scope's STOP: the
    // display is frozen), "HOLD" first when held by hand
    int plain = count(UI_RED), muted = count(UI_MUTED);
    v.autohold = true;
    ui_meter_draw(&v);
    CHECK(count(UI_MUTED) > muted + 30 && count(UI_RED) == plain);
    v.held = true;
    ui_meter_draw(&v);
    CHECK(count(UI_RED) > plain + 100);
    int auto_tag = count(UI_RED);
    v.hold = true;
    ui_meter_draw(&v);
    CHECK(count(UI_RED) > plain && count(UI_RED) < auto_tag);  // the shorter "HOLD" tag instead
    v.autohold = v.held = v.hold = false;
    v.bad = 3;  // bad frames: only in the debug line (owner: a count after every switch was noise)
    ui_meter_draw(&v);
    CHECK(count(UI_RED) == 0);
    v.debug = true;
    ui_meter_draw(&v);
    CHECK(count(UI_RED) > 0);
    v.bad = 0;
    v.debug = false;

    // The digits: one height, inside their box, right-aligned; a 5-digit leading 1 is a narrow half digit, and a reading
    // too wide at 0.8 (-2.4988) draws narrower, never past the box
    static const char *const dv[] = {"12.345", "-12.345", "1.9999", "2.9999", "-2.4988", "-88.888", "OL"};
    int dl[7], dr[7], dt[7], db[7], dhs[7];
    for (int i = 0; i < 7; i++) {
        gfx_clear(UI_BG);
        dhs[i] = ui_meter_digits(8, 40, 304, 148, dv[i], UI_TEXT);
        dl[i] = GFX_W, dr[i] = -1, dt[i] = GFX_H, db[i] = -1;
        for (int y = 0; y < GFX_H; y++) {
            for (int x = 0; x < GFX_W; x++) {
                if (gfx_get(x, y) != UI_TEXT) continue;
                if (x < dl[i]) dl[i] = x;
                if (x > dr[i]) dr[i] = x;
                if (y < dt[i]) dt[i] = y;
                if (y > db[i]) db[i] = y;
            }
        }
        CHECK(dl[i] >= 8 && dr[i] < 312 && dt[i] >= 40 && db[i] < 188 && dr[i] > 300 && dhs[i] == dhs[0]);
    }
    CHECK(dhs[0] >= 105 && dl[2] > dl[3]);  // the half digit starts right of a full 2
    CHECK(dr[4] - dl[4] == dr[5] - dl[5] && dr[3] - dl[3] > 270);  // -2.4988 at 0.7 as -88.888; 2.9999 wide at 0.8

    // Trend: a ramp then OL (top edge, accent) then a gap; nothing outside its box
    static float ring[8] = {1, 2, 3, 4, 5, 0, 0, 0};
    ring[5] = __builtin_inff();
    ring[6] = __builtin_nanf("");
    ring[7] = 6;
    v.trend = (ui_trend_t){ring, ring, 8, 0, 8, 8, 0.1f, "V", 0, UI_CH2};
    gfx_clear(UI_BG);
    ui_trend(20, 100, 200, 50, &v.trend);
    int in = 0, out = 0;
    for (int y = 0; y < GFX_H; y++) {
        for (int x = 0; x < GFX_W; x++) {
            bool box = x >= 20 && x < 220 && y >= 100 && y < 150;
            in += box && gfx_get(x, y) == UI_CH2;
            out += !box && gfx_get(x, y) != UI_BG;
        }
    }
    CHECK(in > 20 && out == 0);
    CHECK(gfx_get(21 + 139 - 2 * 139 / 7, 101) == UI_ACCENT);  // OL point 5 of 8 at the top; plot x 21-160 (labels 54 px)
    // A column with a low and a high value is a bar between them; with equal values it is a point
    static float lo[3] = {2, 1, 2}, hi[3] = {2, 3, 2};
    v.trend = (ui_trend_t){lo, hi, 3, 0, 3, 3, 0.1f, "V", "10s", UI_CH2};
    gfx_clear(UI_BG);
    ui_trend(20, 100, 200, 50, &v.trend);
    int bar = 0, point = 0;
    for (int y = 100; y < 150; y++) {
        bar += gfx_get(91, y) == UI_CH2;   // the middle column of three
        point += gfx_get(21 + 0, y) == UI_CH2;  // the first
    }
    CHECK(bar > 10 && point >= 1 && point <= 2);
    CHECK(count(UI_FRAME) > 0);  // the span label "10s" is drawn at the right
    ui_meter_draw(&v);
    CHECK(count(UI_CLEAR) == 0);
}

static void test_gen_screen(void) {
    ui_gen_view_t v;
    memset(&v, 0, sizeof v);
    uint8_t rows[UI_GEN_ROWS_MAX];
    CHECK(ui_gen_rows(&v, rows) == 6 && rows[4] == UI_GEN_ROW_LOAD && rows[5] == UI_GEN_ROW_OUTPUT);  // sine: no duty or symmetry row
    v.shape = UI_GEN_PULSE;
    CHECK(ui_gen_rows(&v, rows) == 7 && rows[4] == UI_GEN_ROW_DUTY && rows[5] == UI_GEN_ROW_LOAD);
    v.shape = UI_GEN_RAMP;
    CHECK(ui_gen_rows(&v, rows) == 7 && rows[4] == UI_GEN_ROW_SYM);
    v.shape = UI_GEN_ARB;  // a library shape: its Wave row, its name in the status bar and on F1
    v.arb = 6;
    CHECK(ui_gen_rows(&v, rows) == 7 && rows[4] == UI_GEN_ROW_WAVE && !strcmp(ui_gen_shape_label(&v), "Sinc"));
    CHECK(ui_gen_wave(UI_GEN_ARB, 0.5f, 0, 0, 6) == 1 && ui_gen_wave(UI_GEN_ARB, 0, 0, 0, 0) == -1);

    float e = ui_gen_wave(UI_GEN_SINE, 0.25f, 0, 0, 0) - 1, z = ui_gen_wave(UI_GEN_SINE, 0.5f, 0, 0, 0);
    CHECK(e < 0.002f && e > -0.002f && z < 0.002f && z > -0.002f);
    CHECK(ui_gen_wave(UI_GEN_SINE, 0.75f, 0, 0, 0) < -0.998f);
    CHECK(ui_gen_wave(UI_GEN_PULSE, 0.2f, 25, 0, 0) == 1 && ui_gen_wave(UI_GEN_PULSE, 0.3f, 25, 0, 0) == -1);
    CHECK(ui_gen_wave(UI_GEN_RAMP, 0.999f, 0, 100, 0) > 0.99f);  // 100 %: a rising saw
    CHECK(ui_gen_wave(UI_GEN_RAMP, 0.25f, 0, 50, 0) == 0 && ui_gen_wave(UI_GEN_RAMP, 0.75f, 0, 50, 0) == 0);

    v.on = true;
    v.freq_hz = 1000;
    v.amp_mv = 5000;
    v.offset_mv = 2500;  // the highest level, +5 V: still inside the preview
    v.shape = UI_GEN_SQUARE;
    memset(frame + GFX_FRAME_BYTES, 0x55, 16);
    ui_gen_draw(&v);
    CHECK(frame[GFX_FRAME_BYTES] == 0x55);
    CHECK(count(UI_CLEAR) == 0);  // nothing shows the FPGA layer
    CHECK(count(UI_ACCENT) > 200);  // the trace, on: in the generator's colour
    v.on = false;
    ui_gen_draw(&v);
    CHECK(count(UI_GREEN) == 0);  // no ON tag, key or switch
    v.editing = true;
    ui_numedit_begin(&v.edit, 1000, 1, 10000000, 0, 8, "Hz");
    v.sel = 1;
    ui_gen_draw(&v);
    CHECK(count(UI_CLEAR) == 0);
}

// Cursors: lines in the cursor colour over the grid, solid when selected, dotted otherwise; none when off
// A reference of 20 counts in every column but 100-109, which the readout clipped at the save (127)
static bool flat_ref(unsigned n, unsigned off, int8_t *buf, unsigned len) {
    (void)n;
    for (unsigned i = 0; i < len; i++) buf[i] = (int8_t)((off + i) / 2U - 100U < 10U ? 127 : 20);
    return true;
}

static void test_scope_refs(void) {
    static ui_scope_view_t v;
    memset(&v, 0, sizeof v);
    v.state = "AUTO";
    v.ch[0] = (ui_scope_ch_t){true, "1V", "DC", "1X", 0};
    v.trig_ch = 1;
    ui_scope_ref_reader(flat_ref);
    v.refs = 0x02;  // R2
    for (int n = 0; n < UI_SCOPE_REFS; n++) v.ref_gain[n] = 1.0f;
    ui_scope_draw(&v, NULL);
    int x = UI_TRACE_X0 + 50, xc = UI_TRACE_X0 + 105;  // a plain column, a clipped one
    CHECK(gfx_get(x, UI_SCOPE_CY - 20) == UI_VIOLET && gfx_get(x, UI_SCOPE_CY - 21) != UI_VIOLET);  // Fixed: where seen
    CHECK(gfx_get(xc, UI_SCOPE_CY - 127) != UI_VIOLET);  // off the grid: clipped by the drawing
    // Follow: taken at +0.4 div, now at half the V/div and -1 div: 20 counts -> -25 + (20 - 10) * 2 = -5
    v.ref_gain[1] = 2.0f, v.ref_from[1] = 10, v.ref_to[1] = -25;
    ui_scope_draw(&v, NULL);
    CHECK(gfx_get(x, UI_SCOPE_CY + 5) == UI_VIOLET && gfx_get(x, UI_SCOPE_CY - 20) != UI_VIOLET);
    int left = 0;  // the clipped columns are left out (nothing of them anywhere on the grid)
    for (int y = UI_GRID_Y + 1; y < UI_GRID_Y + UI_GRID_H - 1; y++) left += gfx_get(xc, y) == UI_VIOLET;
    CHECK(left == 0 && gfx_get(xc - 6, UI_SCOPE_CY + 5) == UI_VIOLET && gfx_get(xc + 6, UI_SCOPE_CY + 5) == UI_VIOLET);
    v.ref_gain[1] = 0.5f, v.ref_from[1] = 0, v.ref_to[1] = 0;  // twice the V/div: half as high
    ui_scope_draw(&v, NULL);
    CHECK(gfx_get(x, UI_SCOPE_CY - 10) == UI_VIOLET && gfx_get(x, UI_SCOPE_CY - 20) != UI_VIOLET);
    ui_scope_ref_reader(NULL);
}

// A card's title and value fit inside it (ui_softkeys: 4 px in, 2 px spare at the right)
static bool card_fits(const char *title, const char *value) {
    const gfx_font_t *f = ui_card_value_font(value);  // the small bold when too wide for font_medium
    bool ok = gfx_text_width(title, &font_small) <= UI_KEY_W - 6 && gfx_text_width(value, f) <= UI_KEY_W - 6;
    if (!ok) printf("card %s: \"%s\" too wide (%d px of %d)\n", title, value, gfx_text_width(value, f), UI_KEY_W - 6);
    return ok;
}

// The top bar holds both channels' widest readouts and a wide trigger level before the icons at their widest
// (2026-12-04: "10kV GND 1000X" lost its X; since 2026-12-05 the probe is on the F2 card)
static void test_readout_fit(void) {
    static const char *const word[] = {"AUTO", "TRIG", "WAIT", "STOP"};
    for (int i = 0; i < 4; i++) CHECK(2 + gfx_text_width(word[i], &font_small) + 6 + 2 <= UI_SCOPE_READOUT_X);
    // The edge, the source's tag and a level of four digits set over SCPI ("-4.800kV" at 1000X)
    int trig = 9 + 3 + gfx_text_width("2", &font_small) + 6 + 3 + gfx_text_width("-4.800kV", &font_small);
    // From the right: the battery at "100%", the G, U and B pills (icons is 3 px left of the B pill), the record map,
    // the widest rate of every timebase and either channel count, 3 px apart, then the trigger
    int rate = 0;
    char rs[16];
    for (unsigned i = 0; i < TIMEBASE_COUNT; i++) {
        for (int one = 0; one < 2; one++) {
            int w = gfx_text_width(ui_fmt_si_short(rs, (float)timebase_rate(i, one), "S/s"), &font_small);
            rate = w > rate ? w : rate;
        }
    }
    int mx = ui_scope_map_x(), rx = mx - 3 - rate;
    ui_status_t s = {.running = true, .battery = 100, .usb = true, .gen = true, .ble = true};
    int icons = ui_status_bar(&s);
    printf("top bar: trigger %d-%d, rate %d-%d, map %d-%d, pills from %d: %d px to spare\n", UI_SCOPE_READOUT_X,
           UI_SCOPE_READOUT_X + trig, rx, mx - 3, mx, mx + UI_SCOPE_MAP_W, icons + 3, rx - 3 - UI_SCOPE_READOUT_X - trig);
    CHECK(UI_SCOPE_READOUT_X + trig + 3 <= rx && mx + UI_SCOPE_MAP_W <= icons);
}

// The decode table's Data column holds its widest text inside the grid, and UART's (two digits, both marks) before Char
static void test_dec_table_fit(void) {
    static const char *const widest[] = {"ID1ABCDEF0R!?", "FD1ABCDEF0R!?", "CK1ABCDE-!?", "255:FF8000?!", "X0C.01:1!"};
    for (int i = 0; i < 5; i++) CHECK(UI_DEC_DATA_X + gfx_text_width(widest[i], &font_small) + 4 <= UI_GRID_W);
    CHECK(UI_DEC_DATA_X + gfx_text_width("WW!?", &font_small) + 4 <= UI_DEC_CHAR_X);
    CHECK(sizeof ((ui_dec_row_t *)0)->data > strlen(widest[0]));
}

// The record map: the record outlined, the window in grey where the samples put it, the trigger's T in its source's colour
static void test_record_map(void) {
    static ui_scope_view_t v;
    memset(&v, 0, sizeof v);
    v.state = "AUTO";
    v.ch[0] = (ui_scope_ch_t){true, "1V", "DC", "1X", 0};
    v.trig_ch = 1;
    const int X = ui_scope_map_x() + 1, Y = 7;  // the inside's first column; a row inside the strip, under the T's head
    v.map_len = 8000, v.map_start = 1000, v.map_span = 6000, v.map_trig = 4000;  // 1 ms/div: 22 px * 1/8 .. 7/8
    ui_scope_draw(&v, NULL);
    CHECK(gfx_get(X - 1, Y) == UI_FRAME && gfx_get(X + 21, Y) == UI_PANEL && gfx_get(X + 22, Y) == UI_FRAME);
    CHECK(gfx_get(X + 1, Y) == UI_PANEL && gfx_get(X + 2, Y) == UI_MUTED && gfx_get(X + 19, Y) == UI_MUTED);
    CHECK(gfx_get(X + 20, Y) == UI_PANEL);
    CHECK(gfx_get(X + 11, Y) == UI_CH1 && gfx_get(X + 10, 3) == UI_CH1 && gfx_get(X + 12, 4) == UI_CH1);
    CHECK(gfx_get(UI_SCOPE_CX, UI_GRID_Y) == UI_CH1);  // the trigger point over the grid: the source's colour too
    v.trig_ch = 2;
    ui_scope_draw(&v, NULL);
    CHECK(gfx_get(X + 11, Y) == UI_CH2 && gfx_get(X + 10, 3) == UI_CH2 && gfx_get(UI_SCOPE_CX, UI_GRID_Y) == UI_CH2);
    v.map_start = 9000, v.map_span = 1, v.map_trig = -1;  // past the end: 2 px at the right edge, no T
    ui_scope_draw(&v, NULL);
    CHECK(gfx_get(X + 20, Y) == UI_MUTED && gfx_get(X + 21, Y) == UI_MUTED && gfx_get(X + 19, Y) == UI_PANEL);
    CHECK(gfx_get(X + 11, 3) != UI_CH2);
    v.map_len = 0;  // rolling: no map
    ui_scope_draw(&v, NULL);
    CHECK(gfx_get(X - 1, Y) != UI_FRAME && gfx_get(X + 21, Y) != UI_PANEL);
}

// Every value scope_ui.c fill() can put on a card fits it (OpenOSC's cards since 2026-12-05)
static void test_softkey_fit(void) {
    // the meter's widest group values (meter_ui.c)
    CHECK(card_fits("V", "DC/AC/Hz") && card_fits("Res/Cap", UI_OHM_WIDE UI_SPEAKER UI_DIODE " F"));
    for (unsigned i = 0; i < TIMEBASE_COUNT; i++) {  // F1: timebase.c's name, "u" as micro, without ".0"
        char t[16], k[16];
        snprintf(t, sizeof t, "%s", timebase_name(i));
        for (char *p = t; *p; p++) if (*p == 'u') *p = UI_MICRO[0];
        ui_scope_time_value(k, sizeof k, t);
        CHECK(!strstr(k, ".0"));
        for (int v = 0; ui_vdiv_names[v]; v++) {  // with every V/div at the probe tip
            char sv[24];
            ui_scope_scale_value(sv, sizeof sv, ui_vdiv_names[v], t);
            CHECK(card_fits("Scale CH2", sv));  // the quiet key shows the value alone, in the same width
        }
    }
    for (int c = 0; ui_input_names[c]; c++) {  // F2: the channel, its coupling and probe
        for (int p = 0; ui_probe_names[p]; p++) {
            char k[32];
            ui_scope_input_value(k, sizeof k, 2, ui_input_names[c], ui_probe_names[p]);
            CHECK(card_fits("Position", k));
        }
    }
    static const char *const sweep[] = {"CH2 Auto", "CH2 Normal", "CH2 Single", "CH2 Roll"};  // F3: source and sweep
    for (int i = 0; i < 4; i++) CHECK(card_fits("Trigger", sweep[i]));
    static const char *const cur[] = {"Menu", "T1", "T2", "T1+2", "V1", "V2", "V1+2"};  // F4: sk_cursor_name
    for (int i = 0; i < 7; i++) CHECK(card_fits(i ? "Cursor" : "Analyze", cur[i]));

    // The generator's cards (ui_gen_draw): every shape and library shape, the frequency in its card's short form
    // (the exact one only when it fits), every amplitude in mV, the output
    for (int i = 0; i < UI_GEN_ARB; i++) CHECK(card_fits("Wave", ui_shape_names[i]));
    for (int i = 0; genwave_names[i]; i++) CHECK(card_fits("Wave", genwave_names[i]));
    static const float hz[] = {0.001f, 0.123f, 99.999f, 999.999f, 1234.567f, 99999.99f, 123456.7f, 999999.9f,
                               1234567.0f, 23456789.0f, 25e6f};
    for (unsigned i = 0; i < sizeof hz / sizeof hz[0]; i++) {
        char f[24];
        CHECK(card_fits("Frequency", ui_fmt_si_short(f, hz[i], "Hz")));
    }
    for (int mv = 0; mv <= GEN_AMP_MAX_MV; mv++) {
        char a[24];
        if (!card_fits("Amplitude", ui_fmt_si_short(a, (float)mv / 1000.0f, "Vpp"))) CHECK(false);
    }
    CHECK(card_fits("Output", "ON") && card_fits("Output", "OFF"));
    // The number editor's keys, both layouts, with and without a sign
    for (int g = 0; g < 2; g++) {
        for (int neg = 0; neg < 2; neg++) {
            ui_numedit_t e;
            memset(&e, 0, sizeof e);
            e.grid = g;
            e.min = neg ? -1 : 0;
            ui_key_t k[4];
            ui_numedit_keys(&e, k);
            for (int i = 0; i < 4; i++) CHECK(!k[i].title || card_fits(k[i].title, k[i].value));
        }
    }
}

static void test_scope_cursors(void) {
    static ui_scope_view_t v;
    memset(&v, 0, sizeof v);
    v.state = "AUTO";
    v.ch[0] = (ui_scope_ch_t){true, "1V", "DC", "1X", 0};
    v.trig_ch = 1;
    ui_scope_draw(&v, NULL);
    CHECK(count(UI_PINK) == 0);
    v.cursors = true;
    v.cur_ch = 1;
    v.cur_x[0] = 150;  // the grid's centre column
    v.cur_x[1] = 250;
    v.cur_y[0] = 50;
    v.cur_y[1] = -30;  // above the strips along the grid's bottom
    v.cur_s_per_col = 1e-3f / 25;
    v.cur_v_per_count = 0.04f;
    memset(frame + GFX_FRAME_BYTES, 0x55, 16);
    ui_scope_draw(&v, NULL);
    CHECK(frame[GFX_FRAME_BYTES] == 0x55);
    CHECK(UI_SCOPE_CX == 160 && UI_SCOPE_CY == 119);  // the FPGA grid's centre lines, read back on the scope
    int x1 = UI_SCOPE_CX, x2 = UI_GRID_X + 250, y = UI_SCOPE_CY + 10;  // clear of the V lines and the strips
    CHECK(gfx_get(x1, y) == UI_PINK && gfx_get(x1, y + 1) == UI_PINK);    // cursor 1 selected: solid
    CHECK(gfx_get(199, UI_SCOPE_CY + 30) == UI_PINK && gfx_get(200, UI_SCOPE_CY + 30) == UI_CLEAR);  // V2 dotted
    int dots = 0;
    for (int i = 0; i < 6; i++) dots += gfx_get(x2, y + i) == UI_PINK;
    CHECK(dots == 2);                                                       // cursor 2: one pixel in three
    CHECK(gfx_get(199, UI_SCOPE_CY - 50) == UI_PINK && gfx_get(200, UI_SCOPE_CY - 50) == UI_CLEAR);  // V1: the time pair is selected
    v.cur_axis = 1;  // the voltage pair: V1 solid, the time lines dotted
    ui_scope_draw(&v, NULL);
    CHECK(gfx_get(200, UI_SCOPE_CY - 50) == UI_PINK && gfx_get(201, UI_SCOPE_CY - 50) == UI_PINK &&
          gfx_get(200, UI_SCOPE_CY - 49) == UI_CLEAR);
    CHECK(gfx_get(x1, y) != gfx_get(x1, y + 1) || gfx_get(x1, y + 1) != gfx_get(x1, y + 2));  // T1 dotted now
    v.cur_axis = 0;
    v.cur_sel = 2;  // both: both solid
    ui_scope_draw(&v, NULL);
    for (int i = 0; i < 6; i++) CHECK(gfx_get(x2, y + i) == UI_PINK);
    v.cur_x[1] = 400;  // out of range: clamped to the grid's last line
    v.cur_y[1] = 300;
    ui_scope_draw(&v, NULL);
    CHECK(gfx_get(UI_GRID_X + UI_CURSOR_COLS, y) == UI_PINK && gfx_get(UI_GRID_X + UI_CURSOR_COLS + 1, y) != UI_PINK);
    v.cur_axis = 1;
    ui_scope_draw(&v, NULL);
    CHECK(gfx_get(150, UI_SCOPE_CY - 100) == UI_PINK && gfx_get(150, UI_SCOPE_CY - 101) != UI_PINK);  // top line
}

// Soft keys: the card of the F key that owns the arrows has the accent border; none lit when the cursors have them
static void test_scope_softkeys(void) {
    static ui_scope_view_t v;
    memset(&v, 0, sizeof v);
    v.state = "AUTO";
    v.trig_ch = 1;
    static const char *const titles[4] = {"Scale", "Pos", "Trig", "Gen"};
    for (int i = 0; i < 4; i++) v.key_title[i] = titles[i], strcpy(v.key_value[i], "x");  // quiet: values alone
    int y = UI_FOOT_Y + 1 + (UI_FOOT_H - 1) / 2;  // the footer keys' middle row
    for (int sel = 0; sel <= 3; sel++) {
        v.key_sel = (uint8_t)sel;
        ui_scope_draw(&v, NULL);
        for (int k = 0; k < 4; k++) {
            uint8_t edge = (uint8_t)gfx_get(2 + k * (UI_KEY_W + UI_KEY_GAP), y);
            CHECK((edge == UI_ACCENT) == (k == sel - 1));
        }
    }
}

static int32_t store[256];
static int actions;
static int32_t get(uint16_t id) { return store[id & 0xFF]; }
static void set(uint16_t id, int32_t v) { store[id & 0xFF] = v; }
static void act(uint16_t id) { actions += id == UI_SYS_DEFAULTS; }
// As scope_ui.c: unknown ids (submenu rows have 0) are disabled, yet submenus must open
static bool enabled(uint16_t id) { return id != UI_ACQ_MODE && id != 0; }  // Mode stands in for a disabled row
static const ui_menu_ops_t ops = {get, set, act, enabled, NULL};

static void test_menu(void) {
    ui_menu_t m;
    ui_menu_open(&m, &ui_settings_menu, &ops);
    CHECK(ui_menu_is_open(&m) && !strcmp(ui_menu_item(&m)->name, "Channel 1"));
    CHECK(ui_menu_key(&m, KEY_UP) == UI_MENU_REDRAW && !strcmp(ui_menu_item(&m)->name, "System"));  // wraps
    ui_menu_key(&m, KEY_DOWN);
    ui_menu_key(&m, KEY_RIGHT);  // Channel 1
    CHECK(m.depth == 2 && ui_menu_item(&m)->id == UI_CH1_VDIV);  // no Display row: CH1 is always on
    store[UI_CH1_VDIV] = 0;
    ui_menu_key(&m, KEY_LEFT);
    CHECK(store[UI_CH1_VDIV] == 18);  // wraps to 10kV: the list runs to 10 V at 1000X
    char buf[24];
    CHECK(!strcmp(ui_menu_value(&m, ui_menu_item(&m), buf), "10kV"));
    store[UI_CH1_VDIV] = UI_CHOICE_CUSTOM;
    CHECK(!strcmp(ui_menu_value(&m, ui_menu_item(&m), buf), "Custom"));
    ui_menu_key(&m, KEY_LEFT);
    CHECK(store[UI_CH1_VDIV] == 18);
    store[UI_CH1_VDIV] = UI_CHOICE_CUSTOM;
    CHECK(!strcmp(ui_vdiv_names[5 + 3], "5V") && !strcmp(ui_vdiv_names[9 + 6], "1kV"));  // 500 mV at 10X, 10 V at 100X
    CHECK(!strcmp(ui_vdiv_names[0 + 9], "10V") && !strcmp(ui_vdiv_names[9 + 9], "10kV") && !ui_vdiv_names[19]);  // 1000X
    CHECK(!strcmp(ui_probe_names[3], "1000X") && !ui_probe_names[4]);
    ui_menu_key(&m, KEY_F1);
    CHECK(store[UI_CH1_VDIV] == 0);
    ui_menu_key(&m, KEY_DOWN);
    ui_menu_key(&m, KEY_DOWN);
    ui_menu_key(&m, KEY_DOWN);  // Position
    store[UI_CH1_POS] = -125;
    CHECK(!strcmp(ui_menu_value(&m, ui_menu_item(&m), buf), "-1.25div"));
    ui_menu_key(&m, KEY_RIGHT);
    CHECK(m.editing);
    CHECK(ui_menu_key(&m, KEY_UP) == UI_MENU_CHANGED && store[UI_CH1_POS] == -115);  // 0.1 div, applied live
    CHECK(ui_menu_key(&m, KEY_BACK) == UI_MENU_CHANGED && !m.editing && store[UI_CH1_POS] == -125);
    ui_menu_key(&m, KEY_RIGHT);
    ui_menu_key(&m, KEY_UP);
    CHECK(ui_menu_key(&m, KEY_F1) == UI_MENU_CHANGED && !m.editing && store[UI_CH1_POS] == -115);
    CHECK(ui_menu_key(&m, KEY_BACK) == UI_MENU_REDRAW && m.depth == 1);
    CHECK(ui_menu_key(&m, KEY_PLAY) == UI_MENU_IGNORED);

    // Channel 2 starts with Display, a toggle
    ui_menu_open(&m, &ui_settings_menu, &ops);
    ui_menu_key(&m, KEY_DOWN);
    ui_menu_key(&m, KEY_RIGHT);
    CHECK(m.depth == 2 && ui_menu_item(&m)->id == UI_CH2_ON);
    CHECK(ui_menu_key(&m, KEY_RIGHT) == UI_MENU_CHANGED && store[UI_CH2_ON & 0xFF] == 1);  // toggle
    ui_menu_key(&m, KEY_LEFT);
    CHECK(store[UI_CH2_ON & 0xFF] == 0 && m.depth == 2);  // Left flips a toggle, doesn't leave

    // A disabled row (Acquire > Mode in this fake): no change
    ui_menu_open(&m, &ui_settings_menu, &ops);
    for (int i = 0; i < 4; i++) {
        ui_menu_key(&m, KEY_DOWN);
    }
    ui_menu_key(&m, KEY_RIGHT);
    CHECK(ui_menu_item(&m)->id == UI_ACQ_MODE);
    CHECK(ui_menu_key(&m, KEY_RIGHT) == UI_MENU_IGNORED && store[UI_ACQ_MODE] == 0);
    CHECK(ui_menu_key(&m, KEY_LEFT) == UI_MENU_IGNORED);

    // Measure has more rows than fit: the first row shown follows the selection
    ui_menu_open(&m, &ui_settings_menu, &ops);
    for (int i = 0; i < 5; i++) {
        ui_menu_key(&m, KEY_DOWN);
    }
    ui_menu_key(&m, KEY_RIGHT);
    ui_menu_key(&m, KEY_UP);  // wraps to the last row
    CHECK(!strcmp(ui_menu_item(&m)->name, "Duty") && m.stack[1].top > 0);
    CHECK(m.stack[1].sel - m.stack[1].top < (UI_MENU_H - 18) / UI_MENU_ROW);
    ui_menu_key(&m, KEY_DOWN);
    CHECK(m.stack[1].sel == 0 && m.stack[1].top == 0);
    CHECK(ui_menu_key(&m, KEY_LEFT) == UI_MENU_CHANGED && m.depth == 2);  // Source is a choice: steps
    ui_menu_key(&m, KEY_F4);
    ui_menu_key(&m, KEY_F4);
    CHECK(!ui_menu_is_open(&m));

    // Generator, after Display and Reference (Settings is 11 pages); its page opens directly too
    ui_menu_open(&m, &ui_settings_menu, &ops);
    for (int i = 0; i < 9; i++) {
        ui_menu_key(&m, KEY_DOWN);
    }
    ui_menu_key(&m, KEY_RIGHT);
    CHECK(ui_menu_item(&m)->id == UI_GEN_OUTPUT && !strcmp(m.stack[1].page->title, "Generator"));
    store[UI_GEN_AMP] = 1000;
    CHECK(!strcmp(ui_menu_value(&m, &ui_gen_menu.items[4], buf), "1.000Vpp"));
    ui_menu_open(&m, &ui_ch2_menu, &ops);
    CHECK(ui_menu_item(&m)->id == UI_CH2_ON && ui_menu_key(&m, KEY_BACK) == UI_MENU_CLOSED);

    // System > Restore defaults runs the action; drawing a menu touches only the frame
    ui_menu_open(&m, &ui_settings_menu, &ops);
    ui_menu_key(&m, KEY_UP);
    ui_menu_key(&m, KEY_RIGHT);
    for (int i = 0; i < 6; i++) {  // Brightness, Colors, Dim after, Auto off, Wake on, Key beep, Restore defaults
        ui_menu_key(&m, KEY_DOWN);
    }
    CHECK(ui_menu_item(&m)->id == UI_SYS_DEFAULTS);
    CHECK(ui_menu_key(&m, KEY_RIGHT) == UI_MENU_CHANGED && actions == 1);
    memset(frame + GFX_FRAME_BYTES, 0x55, 16);
    ui_menu_draw(&m);
    CHECK(frame[GFX_FRAME_BYTES] == 0x55);
    ui_key_t k[4];
    ui_menu_keys(&m, k);
    CHECK(!strcmp(k[0].value, "Run") && !strcmp(k[3].value, "Back"));
}

// C6: Timebase > Position holds more than the editor's +-50 div after arrow keys or SCPI; opening the editor on it would
// clamp the value to 50 div and apply that on the first key (and Cancel would apply the saturated start value)
static void test_menu_out_of_range(void) {
    ui_menu_t m;
    ui_menu_open(&m, &ui_settings_menu, &ops);
    int tb = -1;
    for (int i = 0; i < ui_settings_menu.count; i++) {
        if (!strcmp(ui_settings_menu.items[i].name, "Timebase")) tb = i;
    }
    CHECK(tb >= 0);
    for (int i = 0; i < tb; i++) ui_menu_key(&m, KEY_DOWN);
    ui_menu_key(&m, KEY_RIGHT);
    ui_menu_key(&m, KEY_DOWN);  // Position
    CHECK(ui_menu_item(&m)->id == UI_TB_POS);
    for (int32_t v = 5001; v <= 1000000; v *= 10) {  // 50.01 div and on: hundredths of a division
        store[UI_TB_POS & 0xFF] = v;
        ui_menu_key(&m, KEY_RIGHT);
        CHECK(!m.editing, "%d: the editor stays shut on a value past its range", (int)v);
        ui_menu_key(&m, KEY_UP);
        ui_menu_key(&m, KEY_DOWN);
        CHECK(store[UI_TB_POS & 0xFF] == v, "%d: nothing was applied (%d)", (int)v, (int)store[UI_TB_POS & 0xFF]);
    }
    ui_key_t k[4];
    store[UI_TB_POS & 0xFF] = 1000000;
    ui_menu_keys(&m, k);
    CHECK(!k[0].live, "the row's key is shown muted");
    store[UI_TB_POS & 0xFF] = -5001;
    ui_menu_key(&m, KEY_RIGHT);
    CHECK(!m.editing, "-50.01 div is past it too");
    for (int32_t v = -5000; v <= 5000; v += 10000) {  // the limits themselves still edit
        store[UI_TB_POS & 0xFF] = v;
        ui_menu_key(&m, KEY_RIGHT);
        CHECK(m.editing, "%d: the editor opens at its own limit", (int)v);
        ui_menu_key(&m, KEY_BACK);
        CHECK(!m.editing && store[UI_TB_POS & 0xFF] == v);
    }
    store[UI_TB_POS & 0xFF] = 0;
    ui_menu_key(&m, KEY_RIGHT);
    CHECK(m.editing, "an ordinary value edits");
    ui_menu_key(&m, KEY_F1);
}

// The frequency's 1, 2 ... 9 x 10^n steps (OpenOSC #38), in the editor and in the Generator menu
static int32_t clamped_set_max = 5000000;
static void set_clamped(uint16_t id, int32_t v) {
    store[id & 0xFF] = id == UI_GEN_FREQ && v > clamped_set_max ? clamped_set_max : v;  // gen_freq_clamp
}

static void test_grid(void) {
    CHECK(ui_grid_step(1000, 1, 1, 25000000) == 2000 && ui_grid_step(2000, -1, 1, 25000000) == 1000);
    CHECK(ui_grid_step(1000, -1, 1, 25000000) == 900 && ui_grid_step(900, 1, 1, 25000000) == 1000);
    CHECK(ui_grid_step(9, 1, 1, 100) == 10 && ui_grid_step(10, -1, 1, 100) == 9 && ui_grid_step(2, -1, 1, 100) == 1 && ui_grid_step(1, -1, 1, 100) == 1);
    CHECK(ui_grid_step(27891, 1, 1, 25000000) == 30000 && ui_grid_step(27891, -1, 1, 25000000) == 20000);  // off the grid
    CHECK(ui_grid_step(20000000, 1, 1, 25000000) == 25000000 && ui_grid_step(25000000, 1, 1, 25000000) == 25000000);
    CHECK(ui_grid_step(25000000, -1, 1, 25000000) == 20000000);  // the limit is off the grid; down returns to it
    CHECK(ui_grid_step(5, -1, 3, 100) == 4 && ui_grid_step(3, -1, 3, 100) == 3 && ui_grid_step(0, 1, 0, 9) == 1);
    for (int32_t p = 1; p <= 1000000; p *= 10) {  // on the grid, a step and its reverse return to the same value
        for (int32_t d = 1; d <= 9; d++) {
            int32_t v = d * p;
            CHECK(ui_grid_step(ui_grid_step(v, 1, 1, 100000000), -1, 1, 100000000) == v, "up and back from %d", (int)v);
            if (v > 1) CHECK(ui_grid_step(ui_grid_step(v, -1, 1, 100000000), 1, 1, 100000000) == v, "down and back from %d", (int)v);
        }
    }
    int32_t walk = 1;  // 1 Hz up to 25 MHz: 9 steps a decade
    int n = 0;
    while (walk < 25000000 && n < 100) {
        walk = ui_grid_step(walk, 1, 1, 25000000);
        n++;
    }
    CHECK(n == 7 * 9 + 2 && walk == 25000000);  // 1..9, 10..90 ... 9M, 10M, 20M, then the limit

    ui_numedit_t e;
    ui_numedit_begin(&e, 1000, 1, 25000000, 0, 8, "Hz");
    ui_numedit_grid(&e);
    CHECK(ui_numedit_key(&e, KEY_UP) == UI_EDIT_CHANGED && e.value == 2000);
    CHECK(ui_numedit_key(&e, KEY_DOWN) == UI_EDIT_CHANGED && e.value == 1000);
    CHECK(ui_numedit_key(&e, KEY_DOWN) == UI_EDIT_CHANGED && e.value == 900 && e.grid);
    ui_key_t k[4];
    ui_numedit_keys(&e, k);
    CHECK(!strcmp(k[2].title, "Steps") && !strcmp(k[1].value, "Digits") && k[1].live);
    CHECK(ui_numedit_key(&e, KEY_LEFT) == UI_EDIT_CHANGED && e.value == 9000 && e.grid);  // a decade up
    CHECK(ui_numedit_key(&e, KEY_RIGHT) == UI_EDIT_CHANGED && e.value == 900 && e.grid);  // and down
    e.value = 3;
    CHECK(ui_numedit_key(&e, KEY_RIGHT) == UI_EDIT_CHANGED && e.value == 1);  // 0.3 Hz: held at the minimum
    CHECK(ui_numedit_key(&e, KEY_RIGHT) == UI_EDIT_NONE && e.value == 1);
    e.value = 9000000;
    CHECK(ui_numedit_key(&e, KEY_LEFT) == UI_EDIT_CHANGED && e.value == 25000000);  // the limit
    e.value = 900;
    CHECK(ui_numedit_key(&e, KEY_F2) == UI_EDIT_CHANGED && !e.grid && e.value == 900 && e.cursor == 1);  // the digits now
    CHECK(ui_numedit_key(&e, KEY_UP) == UI_EDIT_CHANGED && e.value == 910);  // 10 Hz, one below the 100s digit
    ui_numedit_keys(&e, k);
    CHECK(!strcmp(k[2].title, "Adjust"));
    ui_numedit_begin(&e, 1000, 1, 25000000, 0, 8, "Hz");  // a new edit is not on the grid unless asked
    CHECK(!e.grid && ui_numedit_key(&e, KEY_UP) == UI_EDIT_CHANGED && e.value == 1100);

    // Settings > Generator > Frequency: Up and Down step the grid, the shape's limit (5 MHz here) wins
    static const ui_menu_ops_t cops = {get, set_clamped, act, enabled, NULL};
    ui_menu_t m;
    ui_menu_open(&m, &ui_gen_menu, &cops);
    ui_menu_key(&m, KEY_DOWN);
    CHECK(ui_menu_item(&m)->id == UI_GEN_SHAPE);
    ui_menu_key(&m, KEY_DOWN);
    CHECK(ui_menu_item(&m)->id == UI_GEN_WAVE);
    ui_menu_key(&m, KEY_DOWN);
    CHECK(ui_menu_item(&m)->id == UI_GEN_FREQ);
    store[UI_GEN_FREQ] = 3000000;
    ui_menu_key(&m, KEY_RIGHT);
    CHECK(m.editing && m.edit.grid);
    ui_menu_key(&m, KEY_UP);
    CHECK(store[UI_GEN_FREQ] == 4000000);
    ui_menu_key(&m, KEY_UP);
    ui_menu_key(&m, KEY_UP);
    CHECK(store[UI_GEN_FREQ] == 5000000 && m.edit.value == 5000000, "limit: %d, shown %d", (int)store[UI_GEN_FREQ], (int)m.edit.value);
    ui_menu_key(&m, KEY_DOWN);
    CHECK(store[UI_GEN_FREQ] == 4000000);
    ui_menu_key(&m, KEY_RIGHT);  // a decade down, then up to the shape's limit
    CHECK(store[UI_GEN_FREQ] == 400000 && m.edit.grid);
    ui_menu_key(&m, KEY_LEFT);
    ui_menu_key(&m, KEY_LEFT);
    CHECK(store[UI_GEN_FREQ] == 5000000 && m.edit.value == 5000000);
    ui_menu_key(&m, KEY_BACK);
    CHECK(!m.editing && store[UI_GEN_FREQ] == 3000000);
}

// Accent pixels inside the bar's inner rectangle (the box's centre is at 160,120)
static int bar_fill(void) {
    int n = 0;
    const int x = (GFX_W - UI_PROGRESS_W) / 2 + 18, y = (GFX_H - UI_PROGRESS_H) / 2 + 36;
    for (int j = 0; j < 8; j++) {
        for (int i = 0; i < UI_PROGRESS_W - 36; i++) n += gfx_get(x + i, y + j) == UI_ACCENT;
    }
    return n;
}

static void test_progress_geometry(void) {
    const int bx = (GFX_W - UI_PROGRESS_W) / 2, by = (GFX_H - UI_PROGRESS_H) / 2;
    gfx_clear(UI_BG);
    ui_progress_box("Hold to power off", 0, "release to cancel");
    CHECK(gfx_get(bx + 5, by + 5) == UI_PANEL && gfx_get(bx, by) == UI_ACCENT);
    CHECK(gfx_get(bx + 16, by + 34) == UI_FRAME && gfx_get(bx + UI_PROGRESS_W - 17, by + 45) == UI_FRAME);
    CHECK(bar_fill() == 0);
    ui_progress_box("x", 500, NULL);
    CHECK(bar_fill() == (UI_PROGRESS_W - 36) / 2 * 8);
    ui_progress_box("x", 1000, NULL);
    CHECK(bar_fill() == (UI_PROGRESS_W - 36) * 8);
    ui_progress_box("x", 5000, NULL);  // clamped
    CHECK(bar_fill() == (UI_PROGRESS_W - 36) * 8);
    gfx_clear(UI_BG);
    ui_progress_box("Powering off", -1, "never shown");  // title only: no bar, no caption
    CHECK(gfx_get(bx + 16, by + 34) == UI_PANEL && bar_fill() == 0);
    CHECK(count(UI_MUTED) == 0);
}

static void test_loader_screen(void) {
    ui_loader_view_t v = {.state = UI_LOADER_IDLE, .version = "loader V5 slot A", .why = "key held at power-on",
                          .can_start = true};
    gfx_clear(UI_CLEAR);
    ui_loader_screen(&v);
    CHECK(count(UI_CLEAR) == 0);  // every pixel is ours: no FPGA layer under the loader's screen
    CHECK(gfx_get(5, 100) == UI_BG && gfx_get(5, 5) == UI_PANEL);
    int green = count(UI_GREEN), red = count(UI_RED);
    CHECK(green > 50 && red == 0);  // "F1: start the image"
    v.can_start = false;
    ui_loader_screen(&v);
    CHECK(count(UI_GREEN) == 0 && count(UI_RED) > 50);

    v.state = UI_LOADER_RECEIVING;
    v.length = 140924;
    v.received = 0;
    ui_loader_screen(&v);
    CHECK(bar_fill() == 0);
    v.received = 70462;
    ui_loader_screen(&v);
    CHECK(bar_fill() == (UI_PROGRESS_W - 36) / 2 * 8);  // the same bar as the power-off box
    v.received = v.length;
    ui_loader_screen(&v);
    CHECK(bar_fill() == (UI_PROGRESS_W - 36) * 8);
    v.length = 0;  // an update not yet announced: no division by zero
    ui_loader_screen(&v);
    CHECK(bar_fill() == 0);

    v.state = UI_LOADER_DONE;  // the progress box, full, whatever the counts say
    v.received = v.length = 0;
    ui_loader_screen(&v);
    CHECK(bar_fill() == (UI_PROGRESS_W - 36) * 8);
    v.state = UI_LOADER_FAILED;
    v.detail = "CRC mismatch after writing";
    ui_loader_screen(&v);
    CHECK(count(UI_RED) > 50);
    v.detail = NULL;
    ui_loader_screen(&v);  // no reason given
}

// Pages with jump rows: F1-F3 open their row at once and their cards name them; F4 stays Back
static void test_menu_jump(void) {
    ui_menu_t m;
    ui_menu_open(&m, &ui_analyze_menu, &ops);
    ui_key_t k[4];
    ui_menu_keys(&m, k);
    CHECK(!strcmp(k[0].title, "Cursors") && !strcmp(k[1].title, "Measure") && !strcmp(k[2].title, "Decode") &&
          !strcmp(k[3].value, "Close"));
    for (int i = 0; i < 4; i++) CHECK(!k[i].title || gfx_text_width(k[i].title, &font_small) <= UI_KEY_W - 6);  // uncut
    store[UI_DISP_CURSORS & 0xFF] = 0;
    CHECK(ui_menu_key(&m, KEY_F1) == UI_MENU_CHANGED && store[UI_DISP_CURSORS & 0xFF] == 1 && m.depth == 1);  // a toggle
    CHECK(ui_menu_key(&m, KEY_F2) == UI_MENU_REDRAW && m.depth == 2 && !strcmp(m.stack[1].page->title, "Measure"));
    CHECK(ui_menu_key(&m, KEY_BACK) == UI_MENU_REDRAW && m.depth == 1 && m.stack[0].sel == 1);
    CHECK(ui_menu_key(&m, KEY_F3) == UI_MENU_REDRAW && m.depth == 2 && !strcmp(m.stack[1].page->title, "Decode"));
    ui_menu_key(&m, KEY_F4);
    CHECK(m.depth == 1 && ui_menu_key(&m, KEY_F4) == UI_MENU_CLOSED, "F4 leaves, as Back");
    // Settings: the owner's order (Reference added after Display), F1-F3 open Channel 1, Channel 2 and Trigger from the root
    ui_menu_open(&m, &ui_settings_menu, &ops);
    CHECK(!strcmp(ui_settings_menu.title, "Settings") && ui_settings_menu.count == 11);
    static const char *const order[11] = {"Channel 1", "Channel 2", "Trigger", "Timebase",  "Acquire", "Measure",
                                          "Decode",    "Display",   "Reference", "Generator", "System"};
    for (int i = 0; i < 11; i++) CHECK(!strcmp(ui_settings_menu.items[i].name, order[i]));
    CHECK(ui_settings_nogen_menu.count == 10);  // a model without the generator: the same without its row
    for (int i = 0; i < 10; i++) CHECK(!strcmp(ui_settings_nogen_menu.items[i].name, order[i < 9 ? i : 10]));
    ui_menu_keys(&m, k);
    CHECK(!strcmp(k[0].title, "Channel 1") && !strcmp(k[1].title, "Channel 2") && !strcmp(k[2].title, "Trigger"));
    CHECK(ui_menu_key(&m, KEY_F3) == UI_MENU_REDRAW && m.depth == 2 && !strcmp(m.stack[1].page->title, "Trigger"));
    ui_menu_key(&m, KEY_BACK);
    CHECK(m.depth == 1 && m.stack[0].sel == 2);
    CHECK(ui_menu_key(&m, KEY_F2) == UI_MENU_REDRAW && !strcmp(m.stack[1].page->title, "Channel 2"));
    // a page without jump rows is not affected: F1 enters the selected row
    ui_menu_open(&m, &ui_trigger_menu, &ops);
    CHECK(ui_menu_key(&m, KEY_F1) == UI_MENU_CHANGED && m.depth == 1);
    // Trigger page order (OpenOSC #201): Source first, Trigger 50% right after Level, the rest as before
    static const char *const trig[6] = {"Source", "Edge", "Level", "Trigger 50%", "Sweep", "Coupling"};
    CHECK(ui_trigger_menu.count == 8);  // then Force trigger and Save on Single (2026-12-03)
    for (int i = 0; i < 6; i++) CHECK(!strcmp(ui_trigger_menu.items[i].name, trig[i]), "trigger row %d", i);
    CHECK(ui_trigger_menu.items[7].kind == UI_ITEM_TOGGLE && ui_trigger_menu.items[7].id == UI_TRIG_SAVE);
    CHECK(ui_trigger_menu.items[3].kind == UI_ITEM_ACTION && ui_trigger_menu.items[3].id == UI_AN_LEVEL50);
}

// The one progress bar (power-off box, Auto Setup): frame, empty and full
static void test_progress(void) {
    gfx_clear(UI_BG);
    ui_progress_bar(20, 30, 100, 0);
    CHECK(gfx_get(20, 30) == UI_FRAME && gfx_get(21, 36) == UI_BG && gfx_get(22, 32) == UI_BG, "empty");
    ui_progress_bar(20, 30, 100, 500);
    CHECK(gfx_get(22, 32) == UI_ACCENT && gfx_get(22 + 47, 39) == UI_ACCENT && gfx_get(22 + 48, 36) == UI_BG, "half: 48 of 96");
    ui_progress_bar(20, 30, 100, 5000);
    CHECK(gfx_get(22 + 95, 36) == UI_ACCENT && gfx_get(119, 36) == UI_FRAME, "clamped at full");
    ui_progress_box("Auto Setup", 250, "AUTO cancels");
    CHECK(gfx_get((GFX_W - 200) / 2, (GFX_H - 64) / 2) == UI_ACCENT, "box border");
}

// gfx_prof: a fake clock that moves 10 ticks at each read; the outermost call counts once, nested ones not
static uint32_t fake_ticks;
static uint32_t fake_clock(void) { return fake_ticks += 10; }

static void test_prof(void) {
    gfx_clear(0);
    gfx_prof_start(fake_clock);
    gfx_clear(UI_BG);                                 // 10
    gfx_fill(0, 0, 10, 10, UI_TEXT);                  // 10
    gfx_rect(0, 0, 20, 20, UI_TEXT);                  // four lines, each one entry (the fill inside is nested): 40
    gfx_text(0, 0, "AB", &font_small, UI_TEXT);       // text; its pixels and fills inside count once: 10
    gfx_text_scaled(0, 20, "AB", &font_small, UI_TEXT, 2);  // 10
    gfx_prof_t p = gfx_prof_stop();
    CHECK(p.clear == 10 && p.fill == 50 && p.text == 20);
    uint32_t before = fake_ticks;
    gfx_fill(0, 0, 5, 5, UI_TEXT);  // stopped: the clock is not read
    CHECK(fake_ticks == before);
}

int main(void) {
    gfx_init(frame);
    test_prof();
    test_progress_geometry();
    test_loader_screen();
    test_layout();
    test_battery_icon();
    test_palette();
    test_fill_edges();
    test_hdots_reference();
    test_clipping();
    test_text_width();
    test_dirty();
    test_fmt();
    test_numedit();
    test_meter_screen();
    test_gen_screen();
    test_softkey_fit();
    test_readout_fit();
    test_dec_table_fit();
    test_record_map();
    test_scope_cursors();
    test_scope_refs();
    test_scope_softkeys();
    test_menu();
    test_menu_out_of_range();
    test_grid();
    test_menu_jump();
    test_progress();
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("ui: all passed\n");
    return 0;
}
