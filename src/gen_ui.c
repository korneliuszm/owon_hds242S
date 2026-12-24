#include "gen_ui.h"

#include <string.h>

#include "battery.h"
#include "frame.h"
#include "gen.h"
#include "genuser.h"
#include "genwave.h"
#include "keys.h"
#include "modes.h"
#include "log.h"
#include "powermgr.h"
#include "sysmenu.h"
#include "board.h"
#include "uart_scpi.h"
#include "ui/gen_screen.h"
#include "ui/menu.h"
#include "ui/menu_scope.h"
#include "ui_time.h"
#include "usb.h"

_Static_assert((int)UI_GEN_TIMED == (int)GEN_TIMED && (int)UI_GEN_SHAPES == (int)GEN_SHAPES, "the screen's shapes are gen.h's");

#define DRAW_MS 50U  // at most 20 frames a second, as the other screens
#define CHECK_MS 10U
#define TOAST_MS 1500U

static ui_gen_view_t view;
static uint64_t shown;  // gfx_view_hash of the view last drawn
static bool force = true;
static uint32_t last_draw, last_check, toast_until;
static uint8_t sel;     // index into ui_gen_rows()
static bool editing;
static ui_numedit_t edit;
static uint32_t edit_unit;  // GENTIME_*, while a time is edited

// System opens the shared System page (the screen shows all the generator's own settings)
static int32_t sys_get(uint16_t id) {
    int32_t v = 0;
    sysmenu_get(id, &v);
    return v;
}
static void sys_set(uint16_t id, int32_t v) { sysmenu_set(id, v); }
static void sys_action(uint16_t id) { sysmenu_action(id); }
static const ui_menu_ops_t menu_ops = {sys_get, sys_set, sys_action, NULL, NULL, NULL};
static ui_menu_t menu;

uint32_t gen_ui_state(void) { return ui_menu_state(&menu); }

static const struct {
    int32_t min, max;
    uint8_t decimals, digits;
    const char *unit;
    bool grid;
} nums[] = {
    [UI_GEN_ROW_FREQ] = {1, 25000000, 0, 8, "Hz", true},  // gen.h: the limit, every shape
    [UI_GEN_ROW_AMP] = {GEN_AMP_MIN_MV, GEN_AMP_MAX_MV, 3, 4, "Vpp", false},
    [UI_GEN_ROW_OFFSET] = {-GEN_OFFSET_MAX_MV, GEN_OFFSET_MAX_MV, 3, 4, "V", false},
    [UI_GEN_ROW_DUTY] = {1, 99, 0, 2, "%", false},
    [UI_GEN_ROW_SYM] = {0, 100, 0, 3, "%", false},
    [UI_GEN_ROW_RATE] = {GENUSER_RATE_MIN, GENUSER_RATE_MAX, 0, 8, "S/s", true},
    [UI_GEN_ROW_HIGH] = {1, GENTIME_MILLI_MAX, 3, 7, "s", false},  // the timed pulse's: the least and the unit as edited
    [UI_GEN_ROW_LOW] = {1, GENTIME_MILLI_MAX, 3, 7, "s", false},
};

static bool is_time(uint8_t row) { return row == UI_GEN_ROW_HIGH || row == UI_GEN_ROW_LOW; }

static bool user_plays(void) { return gen_shape_now() == GEN_ARB && gen_user(); }

int32_t gen_ui_value(uint8_t row) {
    switch (row) {
    case UI_GEN_ROW_FREQ: return (int32_t)((user_plays() ? gen_out_freq() : gen_freq()) + 0.5);
    case UI_GEN_ROW_RATE: return (int32_t)gen_srate();
    case UI_GEN_ROW_AMP: return (int32_t)gen_amplitude_mv();
    case UI_GEN_ROW_OFFSET: return (int32_t)gen_offset_mv();
    case UI_GEN_ROW_DUTY: return gen_duty();
    case UI_GEN_ROW_SYM: return gen_symmetry();
    case UI_GEN_ROW_HIGH: case UI_GEN_ROW_LOW: return (int32_t)gen_time(row == UI_GEN_ROW_HIGH).milli;
    default: return 0;
    }
}

void gen_ui_apply(uint8_t row, int32_t v) {
    switch (row) {
    case UI_GEN_ROW_FREQ:  // the host's table (the scope's menu): the rate that repeats it at v
        if (user_plays()) gen_set_out_freq((double)v);
        else gen_set_freq(gen_freq_clamp((double)v));
        break;
    case UI_GEN_ROW_RATE: gen_set_srate((double)v); break;
    case UI_GEN_ROW_AMP: gen_set_amplitude(v); break;
    case UI_GEN_ROW_OFFSET: gen_set_offset(v); break;
    case UI_GEN_ROW_DUTY: gen_set_duty((int)v); break;
    case UI_GEN_ROW_SYM: gen_set_symmetry((int)v); break;
    case UI_GEN_ROW_HIGH: case UI_GEN_ROW_LOW: gen_set_time(row == UI_GEN_ROW_HIGH, (struct gentime){(uint32_t)v, edit_unit}); break;
    default: break;
    }
}

static void fill(ui_gen_view_t *v) {
    char toast[sizeof v->toast];
    memcpy(toast, v->toast, sizeof toast);
    memset(v, 0, sizeof *v);
    memcpy(v->toast, toast, sizeof toast);
    v->on = gen_is_on();
    v->usb = usb_configured();
    v->ble = uart_scpi_host_recent(board_millis());
    v->battery = battery_percent();
    v->battery_low = powermgr_battery_low();
    v->battery_charging = battery_charging();
    v->shape = (uint8_t)gen_shape_now();
    double hz = user_plays() ? gen_out_freq() : gen_freq();  // below 1 kHz to the millihertz, else to the hertz
    int64_t m = (int64_t)(hz * 1000.0 + 0.5);
    v->freq_hz = hz < 1000.0 ? (int32_t)(m / 1000) : (int32_t)(hz + 0.5);
    v->freq_mhz = hz < 1000.0 ? (uint16_t)(m % 1000) : 0;
    v->amp_mv = (int32_t)gen_amplitude_mv();
    v->offset_mv = (int32_t)gen_offset_mv();
    v->duty = (uint8_t)gen_duty();
    v->symmetry = (uint8_t)gen_symmetry();
    v->high = gen_time(true);
    v->low = gen_time(false);
    v->arb = (uint8_t)gen_arb();
    if (user_plays()) {
        v->codes = genuser_codes();
        v->points = (uint16_t)genuser_points();
        v->codes_rev = genuser_revision();
    }
    v->rate = gen_srate();
    v->levels_fixed = gen_levels_fixed();
    v->load50 = gen_load_ohm() != 0;
    v->lent_mv = (uint16_t)gen_lent();
    uint8_t rows[UI_GEN_ROWS_MAX];
    int n = ui_gen_rows(v, rows);
    if (sel >= n) sel = (uint8_t)(n - 1);
    v->sel = sel;
    v->editing = editing;
    if (editing) v->edit = edit;
}

static uint8_t row_at(uint8_t i) {
    uint8_t rows[UI_GEN_ROWS_MAX];
    int n = ui_gen_rows(&view, rows);
    return rows[i < n ? i : n - 1];
}

static void toast(const char *a, const char *b, uint32_t now) {
    size_t n = 0;
    for (const char *s = a; *s && n + 1 < sizeof view.toast; s++) view.toast[n++] = *s;
    for (const char *s = b; *s && n + 1 < sizeof view.toast; s++) view.toast[n++] = *s;
    view.toast[n] = 0;
    toast_until = now + TOAST_MS;
}

static void output_toggle(uint32_t now) {
    gen_output(!gen_is_on());  // the top bar, the row and F4 show it (owner, 2026-12-05: toasts for info only)
    (void)now;
}

void gen_ui_shape(enum gen_shape s) { gen_load(s, gen_is_on()); }  // the output stays as it was, as SOUR:FUNC

static void shape_step(int dir) {
    gen_ui_shape((enum gen_shape)(((int)gen_shape_now() + dir + UI_GEN_SHAPES) % UI_GEN_SHAPES));
}

// The library, then User while a table is loaded
static void wave_step(int dir) {
    int n = GENWAVE_COUNT + (genuser_points() ? 1 : 0), w = gen_user() ? GENWAVE_USER : gen_arb();
    w = (w + dir + n) % n;
    if (w == GENWAVE_USER) gen_set_user();
    else gen_set_arb(w);
}

static void load_toggle(uint32_t now) {
    gen_set_load(gen_load_ohm() ? 0 : 50);  // its row and the top bar's 50 ohm show it
    (void)now;
}

static void begin_edit(uint8_t row) {
    if (row >= sizeof nums / sizeof nums[0] || !nums[row].unit) return;
    if (gen_levels_fixed() && (row == UI_GEN_ROW_AMP || row == UI_GEN_ROW_OFFSET)) return;
    int32_t lo = nums[row].min, hi = nums[row].max;  // amplitude and offset: their limits at the load
    if (row == UI_GEN_ROW_AMP) hi = (int32_t)gen_amp_max_mv();
    if (row == UI_GEN_ROW_OFFSET) hi = (int32_t)gen_offset_max_mv(), lo = -hi;
    const char *unit = nums[row].unit;
    if (is_time(row)) {
        edit_unit = gen_time(row == UI_GEN_ROW_HIGH).unit;
        lo = (int32_t)gentime_milli_min(edit_unit);
        unit = ui_gen_time_units[edit_unit];
    }
    ui_numedit_begin(&edit, gen_ui_value(row), lo, hi, nums[row].decimals, nums[row].digits, unit);
    if (nums[row].grid) ui_numedit_grid(&edit);
    editing = true;
}

static void select_row(uint8_t want) {
    uint8_t rows[UI_GEN_ROWS_MAX];
    int n = ui_gen_rows(&view, rows);
    for (int i = 0; i < n; i++) {
        if (rows[i] == want) sel = (uint8_t)i;
    }
}

// The number stays and its unit changes: 1 ms, 1 s, 1 us
static void next_unit(void) {
    edit_unit = (edit_unit + 1U) % GENTIME_UNITS;
    edit.unit = ui_gen_time_units[edit_unit];
    edit.min = (int32_t)gentime_milli_min(edit_unit);
    if (edit.value < edit.min) edit.value = edit.min;
}

// Settings change as they are edited, as in the scope's menus; a refused value snaps back to gen.c's. The timed pulse's
// times change only with Apply: every value on the way would play, on a circuit that may count or act on each pulse
static void edit_key(int key, uint32_t now) {
    uint8_t row = row_at(sel);
    if (is_time(row) && key == KEY_F2) {
        next_unit();
        return;
    }
    int r = ui_numedit_key(&edit, key);
    if (is_time(row)) {
        if (r == UI_EDIT_DONE) gen_ui_apply(row, edit.value);
    } else if (r == UI_EDIT_CHANGED || r == UI_EDIT_CANCEL) {
        gen_ui_apply(row, edit.value);
        edit.value = gen_ui_value(row);
    }
    if (r == UI_EDIT_DONE || r == UI_EDIT_CANCEL) editing = false;
    if (r == UI_EDIT_NONE && (key == KEY_PLAY || key == KEY_AUTO)) output_toggle(now);
}

void gen_ui_key(int key, uint32_t now) {
    force = true;
    int r = sysmenu_msg_key(key);
    if (r == SYSMENU_KEY_RESTORED) {
        menu.depth = 0;
        editing = false;
        gen_ui_toast("Defaults restored", now);
    }
    if (r != SYSMENU_KEY_FREE) return;
    if (ui_menu_is_open(&menu)) {
        if (ui_menu_key(&menu, key) == UI_MENU_IGNORED && key == KEY_SYSTEM) menu.depth = 0;
        return;
    }
    if (key == KEY_SYSTEM && !editing) {
        ui_menu_open(&menu, &ui_system_menu, &menu_ops);
        return;
    }
    if (editing) {
        edit_key(key, now);
        return;
    }
    uint8_t rows[UI_GEN_ROWS_MAX];
    int n = ui_gen_rows(&view, rows);
    uint8_t row = rows[sel < n ? sel : n - 1];
    switch (key) {
    case KEY_UP: sel = (uint8_t)((sel + n - 1) % n); break;
    case KEY_DOWN: sel = (uint8_t)((sel + 1) % n); break;
    case KEY_RIGHT:
        if (row == UI_GEN_ROW_SHAPE) shape_step(1);
        else if (row == UI_GEN_ROW_WAVE) wave_step(1);
        else if (row == UI_GEN_ROW_OUTPUT) output_toggle(now);
        else if (row == UI_GEN_ROW_LOAD) load_toggle(now);
        else begin_edit(row);
        break;
    case KEY_LEFT:
        if (row == UI_GEN_ROW_SHAPE) shape_step(-1);
        else if (row == UI_GEN_ROW_WAVE) wave_step(-1);
        else if (row == UI_GEN_ROW_LOAD) load_toggle(now);
        break;
    case KEY_F1:
        select_row(UI_GEN_ROW_SHAPE);
        shape_step(1);
        break;
    case KEY_F2: {  // the host's table: its sample rate, in the frequency's place; the timed pulse: its times on F2 and F3
        uint8_t r = view.shape == UI_GEN_TIMED ? UI_GEN_ROW_HIGH : user_plays() ? UI_GEN_ROW_RATE : UI_GEN_ROW_FREQ;
        select_row(r);
        begin_edit(r);
        break;
    }
    case KEY_F3: {
        uint8_t r = view.shape == UI_GEN_TIMED ? UI_GEN_ROW_LOW : UI_GEN_ROW_AMP;
        select_row(r);
        begin_edit(r);
        break;
    }
    case KEY_F4: case KEY_PLAY: case KEY_AUTO: output_toggle(now); break;
    case KEY_BACK: view.toast[0] = 0; break;
    default: force = false; break;
    }
}

void gen_ui_repeat(int key, uint32_t now) {
    if (sysmenu_msg_shown()) return;
    if (ui_menu_is_open(&menu)) {
        if (menu.editing || key == KEY_UP || key == KEY_DOWN) ui_menu_key(&menu, key);
        force = true;
        return;
    }
    if (editing || key == KEY_UP || key == KEY_DOWN) gen_ui_key(key, now);
}

bool gen_ui_toast_free(uint32_t now) { return (int32_t)(now - toast_until) >= 0 || !strncmp(view.toast, "FPGA", 4); }

void gen_ui_toast(const char *text, uint32_t now) {
    toast(text, "", now);
    force = true;
}

void gen_ui_enter(void) {
    modes_send_palette(GFX_PALETTE_CD);  // the toolkit's colours, as the other screens load them
    editing = false;
    view.toast[0] = 0;
    fill(&view);  // the rows the first key acts on
    force = true;
}

void gen_ui_redraw(void) { force = true; }  // after an overlay drawn by someone else (power_ui.c): an edit stays open

static void paint(void) {
    ui_gen_draw(&view);
    if (ui_menu_is_open(&menu)) ui_menu_draw(&menu);
    sysmenu_msg_draw();
}

bool gen_ui_poll(uint32_t now) {
    if (view.toast[0] && (int32_t)(now - toast_until) >= 0) view.toast[0] = 0;
    if (sysmenu_msg_tick()) force = true;  // About's clock
    if (now - last_draw < DRAW_MS || (!force && now - last_check < CHECK_MS)) return false;
    last_check = now;
    fill(&view);
    if (!force && gfx_view_hash(&view, sizeof view) == shown) return false;
    ui_time_begin(UI_TIME_GEN);
    frame_send(paint);
    ui_time_end(UI_TIME_GEN);
    shown = gfx_view_hash(&view, sizeof view);
    force = false;
    last_draw = now;
    return true;
}
