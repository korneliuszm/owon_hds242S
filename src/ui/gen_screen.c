#include "gen_screen.h"

#include <string.h>

#include "../genwave.h"
#include "../hot.h"
#include "fonts.h"
#include "menu_scope.h"

// Preview panel under the status bar, settings rows below it, card keys at the bottom (the editor's need them)
#define PREV_X 4
#define PREV_Y 22
#define PREV_W (GFX_W - 8)
#define PREV_H 71                         // 2 rows less since the cards grew to 32 (2026-12-05)
#define PLOT_X (PREV_X + 42)              // left of it: the volt labels ("-500mV")
#define PLOT_W (PREV_X + PREV_W - 6 - PLOT_X)
#define PLOT_Y (PREV_Y + 16)              // a text row above and below the plot: the wave never runs through text
#define PLOT_H (PREV_H - 32)
#define ROWS_Y (PREV_Y + PREV_H + 3)
#define ROW_H 16                          // seven rows end above UI_KEYS_Y
#define MARGIN 4
_Static_assert(ROWS_Y + UI_GEN_ROWS_MAX * ROW_H <= UI_KEYS_Y, "generator rows run into the keys");

int ui_gen_rows(const ui_gen_view_t *v, uint8_t rows[UI_GEN_ROWS_MAX]) {
    int n = 0;
    rows[n++] = UI_GEN_ROW_SHAPE;
    if (v->shape == UI_GEN_TIMED) rows[n++] = UI_GEN_ROW_HIGH, rows[n++] = UI_GEN_ROW_LOW;
    else rows[n++] = v->shape == UI_GEN_ARB && v->codes ? UI_GEN_ROW_RATE : UI_GEN_ROW_FREQ;
    rows[n++] = UI_GEN_ROW_AMP;
    rows[n++] = UI_GEN_ROW_OFFSET;
    if (v->shape == UI_GEN_PULSE) rows[n++] = UI_GEN_ROW_DUTY;
    if (v->shape == UI_GEN_RAMP) rows[n++] = UI_GEN_ROW_SYM;
    if (v->shape == UI_GEN_ARB) rows[n++] = UI_GEN_ROW_WAVE;
    rows[n++] = UI_GEN_ROW_LOAD;
    rows[n++] = UI_GEN_ROW_OUTPUT;
    return n;
}

// sin(2 pi p) by Bhaskara's formula per half period (error under 0.2 %): no libm on the target
static float sine(float p) {
    float u = p < 0.5f ? 2 * p : 2 * p - 1, q = u * (1 - u);
    float s = 16 * q / (5 - 4 * q);
    return p < 0.5f ? s : -s;
}

float ui_gen_wave(uint8_t shape, float p, uint8_t duty, uint8_t symmetry, uint8_t arb) {
    switch (shape) {
    case UI_GEN_ARB: return 2 * genwave_value(arb, p) - 1;
    case UI_GEN_SQUARE: return p < 0.5f ? 1 : -1;
    case UI_GEN_PULSE: return p < duty / 100.0f ? 1 : -1;
    case UI_GEN_TRI: case UI_GEN_RAMP: {
        float r = shape == UI_GEN_TRI ? 0.5f : symmetry / 100.0f;  // rising part of the period
        if (p < r) return -1 + 2 * p / r;
        return 1 - 2 * (p - r) / (1 - r);
    }
    default: return sine(p);
    }
}

const char *ui_gen_shape_label(const ui_gen_view_t *v) {
    if (v->shape == UI_GEN_ARB && v->codes) return genwave_choices[GENWAVE_USER];
    if (v->shape == UI_GEN_ARB) return genwave_names[v->arb < GENWAVE_COUNT ? v->arb : 0];
    return ui_shape_names[v->shape < UI_GEN_SHAPES ? v->shape : 0];
}

const char *const ui_gen_time_units[GENTIME_UNITS] = {UI_MICRO "s", "ms", "s"};

SLOW char *ui_gen_time(char *out, struct gentime t) {
    ui_fmt_fixed(out, (int32_t)t.milli, 3);
    char *e = out + strlen(out);
    while (e[-1] == '0') e--;
    if (e[-1] == '.') e--;
    strcpy(e, ui_gen_time_units[t.unit < GENTIME_UNITS ? t.unit : 0]);
    return out;
}

SLOW struct gentime ui_gen_period(struct gentime high, struct gentime low) {
    uint64_t ns = gentime_ns(high) + gentime_ns(low);
    if (ns < 1000000U) return (struct gentime){(uint32_t)ns, GENTIME_US};
    if (ns < 1000000000U) return (struct gentime){(uint32_t)((ns + 500U) / 1000U), GENTIME_MS};
    return (struct gentime){(uint32_t)((ns + 500000U) / 1000000U), GENTIME_S};
}

// The preview's full scale: the smallest 1-2-5 step from 20 mV to 5 V that holds both levels
static int32_t plot_mv(const ui_gen_view_t *v) {
    static const int32_t steps[] = {20, 50, 100, 200, 500, 1000, 2000, 5000};
    int32_t hi = v->offset_mv + v->amp_mv / 2, lo = v->offset_mv - v->amp_mv / 2, peak = hi > -lo ? hi : -lo;
    for (unsigned i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        if (peak <= steps[i]) return steps[i];
    }
    return 5000;
}

static int mv_y(int32_t mv, int32_t full) {
    if (mv > full) mv = full;
    if (mv < -full) mv = -full;
    return PLOT_Y + PLOT_H / 2 - (int)((int64_t)mv * (PLOT_H / 2) / full);
}

static float view_hz(const ui_gen_view_t *v) { return (float)v->freq_hz + (float)v->freq_mhz / 1000.0f; }

static const char *const hz_units[] = {"Hz", "kHz", "MHz"}, *const sps_units[] = {"S/s", "kS/s", "MS/s"};

// The frequency as set: "1kHz", "12.345kHz", "1.234567MHz", below 1 kHz to the millihertz ("0.4Hz", "50.25Hz"); a
// sample rate alike in UNITS
static char *freq_exact(char *out, int32_t hz, unsigned mhz, const char *const *units) {
    uint32_t f = hz < 0 ? 0 : (uint32_t)hz, div = 1;
    int u = 0;
    while (u < 2 && f >= div * 1000U) div *= 1000U, u++;
    int n = 0;
    char digits[12];
    for (uint32_t ip = f / div; ip || !n; ip /= 10) digits[n++] = (char)('0' + ip % 10);
    char *o = out;
    while (n) *o++ = digits[--n];
    uint32_t frac = f % div;
    if (div == 1) frac = mhz, div = 1000;  // hertz: the millihertz are the fraction
    if (frac) {
        *o++ = '.';
        for (uint32_t d = div / 10; d && frac; d /= 10) {
            *o++ = (char)('0' + frac / d);
            frac %= d;
        }
    }
    for (const char *s = units[u]; *s; s++) *o++ = *s;
    *o = 0;
    return out;
}

static void status_bar(const ui_gen_view_t *v) {
    gfx_fill(0, 0, GFX_W, UI_STATUS_H - 1, UI_BG);
    gfx_hline(0, UI_STATUS_H - 1, GFX_W, UI_FRAME);
    int x = ui_tag(2, 1, 17, "GEN", &font_small, UI_ACCENT, UI_BLACK) + 4;
    x = ui_tag(x, 1, 17, v->on ? "ON" : "OFF", &font_small, v->on ? UI_GREEN : UI_FRAME,
               v->on ? UI_BLACK : UI_TEXT) + 6;
    char f[24];
    x = gfx_text(x, ui_readout_y(0), ui_gen_shape_label(v), &font_small, UI_TEXT) + 6;
    if (v->shape == UI_GEN_TIMED) ui_gen_time(f, ui_gen_period(v->high, v->low));
    else freq_exact(f, v->freq_hz, v->freq_mhz, hz_units);
    x = gfx_text(x, ui_readout_y(0), f, &font_small, UI_TEXT) + 6;
    if (v->load50) gfx_text(x, ui_readout_y(0), "50" UI_OHM, &font_small, UI_ACCENT);  // the figures are at 50 ohm

    int r = GFX_W - 2 - 17;
    ui_battery(r, 5, v->battery, v->battery_low, v->battery_charging);
    ui_link_marks(r - 5, v->usb, v->ble);
}

static int code_y(const ui_gen_view_t *v, unsigned code, int32_t full) {  // 0 the low level, 4095 the high one
    return mv_y(v->offset_mv + (int32_t)(((int64_t)code * 2 - 4095) * v->amp_mv / 8190), full);
}

// The host's table, two periods: each column a line over the codes it spans and from the column before, as a scope
// draws a record, so a table of many points (one bounce a point) shows its envelope
static __attribute__((noinline)) void user_wave(const ui_gen_view_t *v, int32_t full, uint8_t c) {
    uint32_t n = v->points, span = 2U * n;
    int last = 0;
    for (int i = 0; i < PLOT_W; i++) {
        uint32_t j0 = (uint32_t)i * span / PLOT_W, j1 = (uint32_t)(i + 1) * span / PLOT_W;
        if (j1 <= j0) j1 = j0 + 1;
        int lo = i ? last : code_y(v, v->codes[j0 % n], full), hi = lo;
        for (uint32_t j = j0; j < j1; j++) {
            int y = code_y(v, v->codes[j % n], full);
            if (y < lo) lo = y;
            if (y > hi) hi = y;
            last = y;
        }
        gfx_vline(PLOT_X + i, lo, hi - lo + 1, c);
    }
}

// The timed pulse's high part of a period, at least two columns of either level: 1 s in an hour is still seen
SLOW static float timed_part(const ui_gen_view_t *v) {
    float h = (float)gentime_ns(v->high), r = h / (h + (float)gentime_ns(v->low)), least = 4.0f / PLOT_W;
    return r < least ? least : r > 1 - least ? 1 - least : r;
}

// Two periods of the shape; bands that miss it skip the maths
static __attribute__((noinline)) void shape_wave(const ui_gen_view_t *v, int32_t full, uint8_t c) {
    int py = 0;
    float part = v->shape == UI_GEN_TIMED ? timed_part(v) : 0;
    for (int i = 0; i < PLOT_W && gfx_rows_visible(PREV_Y, PREV_H); i++) {
        float p = (float)(2 * i % PLOT_W) / PLOT_W;
        float w = part > 0 ? (p < part ? 1.0f : -1.0f) : ui_gen_wave(v->shape, p, v->duty, v->symmetry, v->arb);
        int y = mv_y(v->offset_mv + (int32_t)(w * v->amp_mv / 2), full);
        if (i) gfx_line(PLOT_X + i - 1, py, PLOT_X + i, y, c);
        py = y;
    }
}

static void preview(const ui_gen_view_t *v) {
    ui_panel(PREV_X, PREV_Y, PREV_W, PREV_H);
    int32_t full = plot_mv(v);  // scaled to the signal, so 1 Vpp is not a flat line
    for (int i = -1; i <= 1; i++) {
        int y = mv_y(i * full, full);
        gfx_hdots(PLOT_X, y, PLOT_W, i ? 4 : 2, UI_FRAME);
        char m[16] = "+";
        if (i) ui_fmt_si_short(i > 0 ? m + 1 : m, (float)(i * full) / 1000.0f, "V");  // "+500mV", "-500mV"
        const char *label = i ? m : "0";
        int w = gfx_text_width(label, &font_small);
        gfx_text(PLOT_X - 4 - w, y - font_small.height / 2, label, &font_small, UI_MUTED);
    }
    uint8_t c = v->on ? UI_ACCENT : UI_MUTED;
    if (v->shape == UI_GEN_ARB && v->codes && v->points) {
        user_wave(v, full, c);
    } else {
        shape_wave(v, full, c);
    }

    // Levels at the load, right-aligned: "High 500mV  Low -500mV"
    char a[24];
    int32_t level[2] = {v->offset_mv - v->amp_mv / 2, v->offset_mv + v->amp_mv / 2};
    static const char *const names[2] = {"Low ", "High "};
    int r = PREV_X + PREV_W - 6, ty = PREV_Y + 3;
    for (int i = 0; i < 2; i++) {
        r -= gfx_text_width(ui_fmt_si_short(a, (float)level[i] / 1000.0f, "V"), &font_small);
        gfx_text(r, ty, a, &font_small, UI_TEXT);
        r -= gfx_text_width(names[i], &font_small);
        gfx_text(r, ty, names[i], &font_small, UI_MUTED);
        r -= 10;
    }

    if (view_hz(v) > 0 || v->shape == UI_GEN_TIMED) {
        char t[24];
        if (v->shape == UI_GEN_TIMED) ui_gen_time(t, ui_gen_period(v->high, v->low));
        else ui_fmt_si_short(t, 1.0f / view_hz(v), "s");
        int x = PREV_X + PREV_W - 6 - gfx_text_width(t, &font_small);
        int y = PREV_Y + PREV_H - 3 - font_small.height;
        gfx_text(x, y, t, &font_small, UI_TEXT);
        gfx_text(x - gfx_text_width("Period ", &font_small), y, "Period ", &font_small, UI_MUTED);
    }
    if (!v->on) {
        gfx_text(PLOT_X + 4, PREV_Y + 3, "Output off", &font_small, UI_MUTED);
    }
    if (v->lent_mv) {  // the rows are the generator's, for later; Output is the pulse's
        char t[24] = "Trigger out 0-";
        ui_fmt_fixed(t + strlen(t), v->lent_mv / 100, 1);
        strcat(t, "V");
        ui_tag(PREV_X + (PREV_W - gfx_text_width(t, &font_small)) / 2 - 3, PREV_Y + PREV_H / 2 - 6, 11, t, &font_small, UI_ACCENT,
               UI_BLACK);
    }
    if (v->load50) {  // Gen Out is a 50 ohm source: with nothing connected the jack carries twice the figures
        ui_fmt_si_short(a, (float)v->amp_mv / 500.0f, "Vpp");
        int x = gfx_text(PLOT_X + 4, PREV_Y + PREV_H - 3 - font_small.height, "Open circuit ", &font_small, UI_MUTED);
        gfx_text(x, PREV_Y + PREV_H - 3 - font_small.height, a, &font_small, UI_ACCENT);
    }
}

static const char *row_name(uint8_t row) {
    static const char *const names[] = {"Shape", "Frequency", "Amplitude", "Offset", "Duty",
                                        "Symmetry", "Output", "Load", "Wave", "Sample rate", "High time", "Low time"};
    return names[row];
}

static bool row_live(const ui_gen_view_t *v, uint8_t row) {
    return !(v->levels_fixed && (row == UI_GEN_ROW_AMP || row == UI_GEN_ROW_OFFSET || row == UI_GEN_ROW_LOAD));
}

// S into BUF at AT (-1: at its end), without its NUL unless at the end
static void copy_at(char *buf, int at, const char *s) {
    if (at < 0) {
        for (at = 0; buf[at]; at++) {
        }
        while ((buf[at++] = *s++)) {
        }
        return;
    }
    while (*s) buf[at++] = *s++;
}

static const char *row_value(const ui_gen_view_t *v, uint8_t row, char *buf) {
    switch (row) {
    case UI_GEN_ROW_SHAPE: return ui_shape_names[v->shape < UI_GEN_SHAPES ? v->shape : 0];
    case UI_GEN_ROW_WAVE:
        if (!v->codes) return genwave_names[v->arb < GENWAVE_COUNT ? v->arb : 0];
        ui_fmt_fixed(buf + 6, v->points, 0);  // "User, 1024 points"
        copy_at(buf, 0, "User, ");
        copy_at(buf, -1, " points");
        return buf;
    case UI_GEN_ROW_RATE: return freq_exact(buf, (int32_t)v->rate, 0, sps_units);
    case UI_GEN_ROW_FREQ: return freq_exact(buf, v->freq_hz, v->freq_mhz, hz_units);
    case UI_GEN_ROW_AMP: return ui_fmt_si_short(buf, (float)v->amp_mv / 1000.0f, "Vpp");
    case UI_GEN_ROW_OFFSET: return ui_fmt_si_short(buf, (float)v->offset_mv / 1000.0f, "V");
    case UI_GEN_ROW_HIGH: return ui_gen_time(buf, v->high);
    case UI_GEN_ROW_LOW: return ui_gen_time(buf, v->low);
    case UI_GEN_ROW_LOAD: return v->load50 ? "50" UI_OHM : "High-Z";
    case UI_GEN_ROW_DUTY:
    case UI_GEN_ROW_SYM: {
        ui_fmt_fixed(buf, row == UI_GEN_ROW_DUTY ? v->duty : v->symmetry, 0);
        int n = 0;
        while (buf[n]) n++;
        buf[n] = '%';
        buf[n + 1] = 0;
        return buf;
    }
    default: return "";
    }
}

// As the menu's rows (menu.c): name left, value right; the selected row highlighted, a number edited in place
static void row(const ui_gen_view_t *v, uint8_t id, int y, bool sel) {
    const int x = MARGIN, w = GFX_W - 2 * MARGIN;
    if (sel) {
        gfx_fill(x, y, w, ROW_H, UI_SELECT);
        gfx_fill(x, y, 2, ROW_H, UI_ACCENT);
    }
    bool live = row_live(v, id);
    gfx_text_box(x + 6, y, 120, ROW_H, row_name(id), &font_medium, live ? UI_TEXT : UI_MUTED, GFX_LEFT);  // as menu.c
    int vx = x + w - 6;
    if (id == UI_GEN_ROW_OUTPUT) {
        gfx_text_box(vx - 60, y, 60, ROW_H, v->on ? "ON" : "OFF", &font_medium, v->on ? UI_GREEN : UI_MUTED, GFX_RIGHT);
        return;
    }
    if (sel && v->editing) {
        ui_numedit_draw(&v->edit, vx - 140, y, 140, ROW_H, &font_medium);
        return;
    }
    char buf[24];
    const char *s = row_value(v, id, buf);
    uint8_t vc = !live ? UI_MUTED : sel ? UI_ACCENT : UI_TEXT;
    int ty = gfx_text_top(y, ROW_H, &font_medium);  // values in font_medium, as the names
    if (sel && (id == UI_GEN_ROW_SHAPE || id == UI_GEN_ROW_LOAD || id == UI_GEN_ROW_WAVE)) {  // a choice: Left and Right
        int r = gfx_text(vx - gfx_char_width('>', &font_medium), ty, ">", &font_medium, UI_MUTED);
        int l = r - gfx_char_width('>', &font_medium) - 3 - gfx_text_width(s, &font_medium);
        gfx_text(l, ty, s, &font_medium, vc);
        gfx_text(l - 3 - gfx_char_width('<', &font_medium), ty, "<", &font_medium, UI_MUTED);
        return;
    }
    gfx_text_box(vx - 140, y, 140, ROW_H, s, &font_medium, vc, GFX_RIGHT);
    if (!live && sel) {
        gfx_text(x + 96, y + 3, "fixed: calibration", &font_small, UI_MUTED);
    }
}

SLOW static const char *time_card(char *out, struct gentime t) {  // as the row, rounded only when too long for the card
    if (gfx_text_width(ui_gen_time(out, t), &font_small) > UI_KEY_W - 6) ui_fmt_si_short(out, (float)gentime_ns(t) * 1e-9f, "s");
    return out;
}

// Past the fast flash with what the compiler puts into it, but for the two wave loops (noinline: a pass a column)
SLOW void ui_gen_draw(const ui_gen_view_t *v) {
    gfx_clip_reset();
    gfx_clear(UI_BG);  // never 0: the FPGA layer stays hidden on this screen
    status_bar(v);
    if (gfx_rows_visible(PREV_Y, PREV_H)) preview(v);  // its wave costs a float evaluation per column: only its bands
    uint8_t rows[UI_GEN_ROWS_MAX];
    int n = ui_gen_rows(v, rows);
    for (int i = 0; i < n; i++) {
        if (gfx_rows_visible(ROWS_Y + i * ROW_H, ROW_H)) row(v, rows[i], ROWS_Y + i * ROW_H, i == v->sel);
    }

    ui_key_t k[4];
    char f[24], a[24];
    if (v->editing) {
        ui_numedit_keys(&v->edit, k);
        uint8_t id = rows[v->sel < n ? v->sel : n - 1];
        if (id == UI_GEN_ROW_HIGH || id == UI_GEN_ROW_LOW) k[1] = (ui_key_t){"Unit", v->edit.unit, 0, true};
    } else {
        k[0] = (ui_key_t){"Wave", ui_gen_shape_label(v), 0, true};  // OpenOSC's titles
        bool rate = v->shape == UI_GEN_ARB && v->codes;  // the host's table: its sample rate, as OpenOSC's F2
        if (rate) freq_exact(f, (int32_t)v->rate, 0, sps_units);
        else freq_exact(f, v->freq_hz, v->freq_mhz, hz_units);  // as the row and top bar, rounded only when too long for the card
        if (gfx_text_width(f, &font_small) > UI_KEY_W - 6) {
            ui_fmt_si_short(f, rate ? (float)v->rate : view_hz(v), rate ? "S/s" : "Hz");
        }
        k[1] = (ui_key_t){rate ? "Sample rate" : "Frequency", f, 0, true};
        k[2] = (ui_key_t){"Amplitude", ui_fmt_si_short(a, (float)v->amp_mv / 1000.0f, "Vpp"), 0, !v->levels_fixed};
        if (v->shape == UI_GEN_TIMED) {
            k[1] = (ui_key_t){"High time", time_card(f, v->high), 0, true};
            k[2] = (ui_key_t){"Low time", time_card(a, v->low), 0, true};
        }
        k[3] = (ui_key_t){"Output", v->on ? "ON" : "OFF", v->on ? UI_GREEN : 0, true};
    }
    ui_softkeys(k, UI_KEYS_Y, UI_KEYS_H, -1);
    if (v->toast[0]) {
        ui_toast_at(v->toast, UI_ACCENT, PREV_Y + PREV_H - 24);
    }
}
