// Stock's switch (:MODe handler 0801C3A8, mode byte 20001C70: 0 OSC, 1 AG, 2 DMM), per screen:
// - OSC: acquisition back on (0801050C(0)), USART1 RX interrupt off.
// - DMM: RX interrupt on; U15 started (reg 0xAA bit 0, 500 ms, EE, volts: 08019C08(1)) only if its 300 s
//   keep-alive 200003C0 ran out (then reloaded, 0803F5C4), else left running; acquisition stopped (0801050C(1)).
// - AG: RX interrupt off, acquisition stopped (0801050C(1)); PB9 high, so the Play/Pause light is off.
// Outside DMM stock's loop clears 0xAA bit 0 once the keep-alive is over (08035A78). The generator output is
// left as it is by every switch. Details and our differences: docs/internals.md "Mode switching versus stock".
#ifdef BOARD_HDS242S_V12
#include "xy_app.h"
#endif
#include "modes.h"

#include <string.h>

#include "lcd.h"
#include "scheme.h"

#include "autoset.h"
#include "selfcal.h"
#include "board.h"
#include "decode_scpi.h"
#include "autouart_app.h"
#include "deepread.h"
#include "gen.h"
#include "gen_ui.h"
#include "keys.h"
#include "led.h"
#include "log.h"
#include "logs_app.h"
#include "meter.h"
#include "meter_ui.h"
#include "scope.h"
#include "scope_ui.h"
#include "scpi.h"
#include "scrpng.h"
#include "shots.h"
#include "sysmenu.h"
#include "uart_scpi.h"
#include "usb.h"
#include "ui/gfx.h"
#include "debug_scpi.h"
#include "res.h"
#include "powermgr.h"
#include "ui/meter_screen.h"
#include "wake.h"

#define SCOPE_POLL_MS 20U  // about stock's main-loop pass, which reads 0x3E and 0x3C once

static enum app_mode mode;
static bool scope_wish = true;  // run state to return to (scope_init leaves it running)
static bool led_on;
static bool trend_due;  // the meter's trend waits for its place in the record buffer
static const char *ver;
static uint32_t last_poll, frames;

// The meter's trend lives in the record buffer, at its end (long replies are built from its start): deep
// reads and decodes are refused while the meter screen is up (decode_scpi_gate), so neither holds its own.
_Static_assert(sizeof(struct meter_trend) + 8U <= DEEP_LEN, "the meter trend must fit in the record buffer");
static struct meter_trend *meter_trend_storage(void) {
    uintptr_t end = (uintptr_t)(deep_buffer() + DEEP_LEN);
    return (struct meter_trend *)((end - sizeof(struct meter_trend)) & ~(uintptr_t)7U);
}

static void run_led(bool on) {  // PB9: green while low, red otherwise (board.c)
    if (on != led_on) board_run_led(on);
    led_on = on;
}

// The key light's pattern for the screen shown (led.c): follows a Single capture that stopped by itself, keys and SCPI
static uint32_t trig_ms;
static void key_light(uint32_t now) {
    struct led_in in = {.screen = mode == MODE_METER ? LED_METER : mode == MODE_GEN ? LED_GEN : LED_SCOPE,
                        .gen_on = gen_is_on(), .battery_low = powermgr_battery_low()};
    if (mode == MODE_SCOPE) {
        struct scope_info si;
        struct scope_trigger t;
        scope_info(&si);
        scope_trigger(&t);
        in.running = si.running;
        in.waiting = si.state == SCOPE_READY;
        in.single = t.sweep == SCOPE_SWEEP_SINGLE;
        if (si.running && si.state == SCOPE_TRIG) trig_ms = now ? now : 1;
        in.trig_ms = trig_ms;
    } else if (mode == MODE_METER) {
        meter_ui_tick(now);
        meter_ui_led(&in.hold, &in.warn, &in.reading_ms);
    }
    run_led(led_green(&in, now));
}

static bool scope_running(void) {
    struct scope_info si;
    scope_info(&si);
    return si.running;
}

// Running and no Stop waiting: what the scope comes back as from another screen
static bool scope_runs_on(void) {
    struct scope_info si;
    scope_info(&si);
    return si.running && !si.stopping;
}

static void leave(enum app_mode m) {
    switch (m) {
    case MODE_SCOPE:
        au_cancel();
        autoset_cancel();  // its measurements would stop with this screen
#ifdef BOARD_HDS242S_V12
        xy_app_cancel();   // the tester gives the generator and the channels back
#endif
        selfcal_cancel();
        scope_ui_single_save_clear();  // a save not yet started would show another screen
        scope_wish = scope_runs_on();
        if (scope_running()) scope_stop_now();  // stock stops the acquisition for the other screens
        break;
    case MODE_METER:
        meter_suspend();
        meter_ui_lend(NULL);
        trend_due = false;
        break;
    default: break;
    }
}

static void enter(enum app_mode m, uint32_t now) {
    switch (m) {
    case MODE_SCOPE:
        scope_resume(scope_wish || scope_running());  // a sweep set over SCPI meanwhile also started it
        scope_ui_init(ver);  // palette, frame and a full redraw
        break;
    case MODE_METER:
        meter_resume();
        meter_ui_enter(now);
        trend_due = true;
        break;
    case MODE_GEN: gen_ui_enter(); break;
    default: break;
    }
}

bool modes_set(enum app_mode m, uint32_t now) {
    if (m >= MODE_COUNT || (m == MODE_GEN && !gen_present())) return false;
    if (m == mode) return true;
    log_printf("mode %s -> %s", modes_name(mode), modes_name(m));
    leave(mode);
    sysmenu_msg_close();  // shared by the meter and generator screens: never left open behind another
    mode = m;
    enter(m, now);
    return true;
}

void modes_init(enum app_mode boot, const char *version) {
    ver = version;
    meter_init(false);  // volts, U15 off: started when the meter screen is entered
    mode = MODE_SCOPE;  // scope_init left the acquisition running
    board_run_led_init(true);
    led_on = true;
    scope_ui_init(ver);
    if (boot != MODE_SCOPE) modes_set(boot, board_millis());
}

uint32_t modes_ui_state(void) {
    return mode == MODE_METER ? meter_ui_state() : mode == MODE_GEN ? gen_ui_state() : scope_ui_state();
}

// Wake on measurement: the screen on show had an event of its own (a meter reading that moved a tenth of its range, a
// triggered capture). Events while another screen stood or the option was off never count later.
static bool measured(void) {
    static struct wake_meter wm;
    static uint32_t frames, trigs;
    int on = powermgr_wake();
    struct meter_stats st;
    struct scope_info si;
    meter_stats(&st);
    scope_info(&si);
    bool new_frame = st.frames != frames, triggered = si.trig_polls != trigs;
    frames = st.frames;
    trigs = si.trig_polls;
    if (mode == MODE_METER && (on == WAKE_METER || on == WAKE_BOTH)) {
        if (!new_frame) return false;
        struct meter_session s;
        meter_session(&s);
        bool usable = s.have && !s.hold && !s.held && !meter_busy() && s.func != METER_DCMV && s.func != METER_ACMV;
        // OL counts as past full scale, so leads put on a part (OL to a value) wake too; with no range to scale by
        // (continuity, diode) a value is 0, so only that change counts
        int p = s.ol ? 1100 : ui_meter_permille((float)s.shown, s.last.range_label);
        if (p < 0) p = 0;
        else if (!s.ol && s.shown < 0) p = -p;
        return wake_meter_moved(&wm, s.func, s.last.range_label, s.rel, p, usable);
    }
    wm.armed = false;
    return mode == MODE_SCOPE && (on == WAKE_SCOPE || on == WAKE_BOTH) && triggered && si.running;
}

static void toast_shots(uint32_t now);

// Trigger > Save on Single: the Save key's path once the finished capture is on the screen; a busy record buffer is
// waited out for up to 5 s, and a new run meanwhile (the stopped trace gone) drops it
static void single_save_poll(uint32_t now) {
    uint32_t since;
    if (!scope_ui_single_save_due(now, &since)) return;
    if (scope_running()) {
        scope_ui_single_save_clear();
    } else if (res_save_may_start()) {
        scope_ui_single_save_clear();
        if (!shots_request(modes_name(mode), now)) toast_shots(now);
        else logs_app_saved(true, now);
    } else if (now - since >= 5000U) {
        scope_ui_single_save_clear();
        modes_toast("Busy: not saved", now);
    }
}

void modes_poll(uint32_t now) {
    meter_poll();  // also in the other modes: U15's keep-alive
    scope_relay_poll();  // and the attenuator pulse's end (stock's loop does it in every screen)
    if (mode == MODE_SCOPE) {
        if (now - last_poll >= SCOPE_POLL_MS) {
            scope_poll();
            last_poll = now;
        }
        single_save_poll(now);
    }
    // A reply to a host begun on the scope screen may still be read out of the trend's place
    if (trend_due && res_record_may_read()) {
        meter_ui_lend(meter_trend_storage());
        trend_due = false;
    }
    key_light(now);
    if (measured()) powermgr_activity(now);
}

bool modes_draw(uint32_t now) {
    bool sent = mode == MODE_SCOPE ? scope_ui_poll(now) : mode == MODE_METER ? meter_ui_poll(now) : gen_ui_poll(now);
    if (sent) frames++;
    return sent;
}

static void toast_shots(uint32_t now) {  // why a save did not start: Busy, No data flash
    char m[24];
    if (shots_take_message(m, sizeof m)) modes_toast(m, now);
}

void modes_key(int key, uint32_t now) {
    if (key == KEY_MODE) return;  // a tap acts at its release, a hold at the hold (OpenOSC #293)
    if (key == KEY_SAVE) {  // a screenshot of whatever is shown, menus and prompts included
        if (!res_save_may_start()) modes_toast("Busy, try again", now);  // it works in the record buffer (res.c)
        else if (!shots_request(modes_name(mode), now)) toast_shots(now);
        else logs_app_saved(mode == MODE_SCOPE, now);  // and the stopped record beside it
        return;
    }
    switch (mode) {
    case MODE_SCOPE: scope_ui_key(key, now); break;
    case MODE_METER: meter_ui_key(key, now); break;
    default: gen_ui_key(key, now); break;
    }
}

// Mode tapped (released before its hold): scope and meter in turn; from the generator, the scope
void modes_key_release(int key, unsigned holds, uint32_t now) {
    if (key == KEY_MODE && holds == 0) modes_set(mode == MODE_SCOPE ? MODE_METER : MODE_SCOPE, now);
}

void modes_key_hold(int key, uint32_t now) {
    if (key == KEY_MODE) {  // held: the generator; from the generator, the meter
        if (!modes_set(mode == MODE_GEN ? MODE_METER : MODE_GEN, now)) modes_toast("No generator", now);
        return;
    }
    if (mode == MODE_SCOPE) scope_ui_hold(key, now);
    else if (mode == MODE_METER) meter_ui_hold(key, now);
}

void modes_key_repeat(int key, unsigned n, uint32_t now) {
    if (mode == MODE_SCOPE) scope_ui_repeat(key, n, now);
    else if (mode == MODE_GEN) gen_ui_repeat(key, now);
    else meter_ui_repeat(key);
}

void modes_toast_behind(const char *text, uint32_t now) {
    bool free = mode == MODE_SCOPE ? scope_ui_toast_free(now) : mode == MODE_METER ? meter_ui_toast_free(now) : gen_ui_toast_free(now);
    if (!free) return;
    if (mode == MODE_SCOPE) scope_ui_toast(text, now);
    else if (mode == MODE_METER) meter_ui_toast(text, now);
    else gen_ui_toast(text, now);
}

void modes_toast(const char *text, uint32_t now) {
    if (mode == MODE_SCOPE) scope_ui_toast(text, now);
    else if (mode == MODE_METER) meter_ui_toast(text, now);
    else gen_ui_toast(text, now);
}

enum app_mode modes_current(void) { return mode; }
bool modes_run_led(void) { return led_on; }

uint16_t modes_palette_cd(void) { return mode == MODE_SCOPE ? scope_ui_palette_cd() : GFX_PALETTE_CD; }

void modes_send_palette(uint16_t cd) {
    uint16_t pal[14];
    memcpy(pal, scheme_palette, sizeof scheme_palette);
    pal[13] = cd;
    lcd_palette(pal, 14);
}

const char *modes_name(enum app_mode m) {
    static const char *const names[] = {"OSC", "DMM", "AG"};
    return m < MODE_COUNT ? names[m] : "?";
}

void modes_scope_run(bool run) {
    if (mode == MODE_SCOPE) scope_run(run);
    else scope_wish = run;
}

// ---- SCPI ----

// A line that follows another at once would answer -200 if the gate were the TX ring's (res.c)
static bool decode_allowed(void) { return mode == MODE_SCOPE && res_decode_may_run(); }

void modes_scpi_register(void) { decode_scpi_gate(decode_allowed); }
