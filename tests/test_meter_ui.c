// meter_ui.c, included by the test, over the real toolkit, formats and beeper with a fake meter that takes frames: what
// the screen's view, the statistics, the trend and the beeper get. "test_meter_ui <folder>" also writes the screens as PPM.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/meter_ui.c"
#include "beep.h"
#include "fpga.h"

static int fails, checks;
#define CHECK(c)                                                \
    do {                                                        \
        checks++;                                               \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

// --- fakes -------------------------------------------------------------------------------------------------------
static uint32_t now = 1000;
static int buzzer, sounds;  // the register, and how often it went on
void fpga_write(uint8_t r, uint16_t v) {
    if (r != FPGA_BUZZER) return;
    if (v && !buzzer) sounds++;
    buzzer = v;
}
uint16_t fpga_read(uint8_t r) { return (void)r, 0; }
uint32_t board_millis(void) { return now; }
int battery_percent(void) { return 72; }
bool battery_charging(void) { return false; }
bool powermgr_battery_low(void) { return false; }
bool usb_configured(void) { return true; }
bool uart_scpi_host_recent(uint32_t t) { return (void)t, false; }
void ui_time_begin(int s) { (void)s; }
void ui_time_end(int s) { (void)s; }
void log_printf(const char *fmt, ...) { (void)fmt; }
void modes_send_palette(uint16_t cd) { (void)cd; }
static enum app_mode mode = MODE_METER;
enum app_mode modes_current(void) { return mode; }
static int draws;
void frame_send(frame_paint_t p) { p(), draws++; }
bool logs_app_meter_log(void) { return false; }
bool logs_app_set_meter_log(bool on, uint32_t t) { return (void)on, (void)t, true; }
unsigned logs_app_interval(void) { return 0; }
void logs_app_set_interval(unsigned i) { (void)i; }
bool sysmenu_get(uint16_t id, int32_t *v) { return (void)id, (void)v, false; }
bool sysmenu_set(uint16_t id, int32_t v) { return (void)id, (void)v, false; }
bool sysmenu_action(uint16_t id) { return (void)id, false; }
bool sysmenu_msg_shown(void) { return false; }
bool sysmenu_msg_tick(void) { return false; }
int sysmenu_msg_key(int key) { return (void)key, SYSMENU_KEY_FREE; }
void sysmenu_msg_draw(void) {}

static struct meter_session ses;
static struct meter_decoded newest;
static uint32_t seq;
static enum meter_func target;
static enum meter_link link = METER_LINK_OK;
static int current_selects;  // selections of a current function: none here may come by itself
bool meter_latest(struct meter_reading *r) {
    memset(r, 0, sizeof *r);
    r->seq = seq;
    r->d = newest;
    return seq != 0;
}
uint32_t meter_fed(struct meter_decoded *d) { return *d = newest, seq; }
void meter_session(struct meter_session *s) { *s = ses; }
void meter_stats(struct meter_stats *s) { memset(s, 0, sizeof *s); }
enum meter_link meter_link(void) { return link; }
enum meter_func meter_target(void) { return target; }
bool meter_is_current(enum meter_func f) { return meterfmt_is_current(f); }
bool meter_freq_enabled(void) { return true; }
const char *meter_func_name(enum meter_func f) { return meterfmt_func_name(f); }
bool meter_select(enum meter_func f, bool allow) {
    if (meterfmt_is_current(f)) current_selects++;
    (void)allow;
    target = f;
    meterfmt_session_restart(&ses, ses.func);
    return true;
}
bool meter_range_step(void) { return true; }
static int autoranges;
bool meter_autorange(void) { return autoranges++, true; }
static enum meter_nudge nudge_reply;
static int nudges;  // up counts 1, down 100
enum meter_nudge meter_range_nudge(bool up, const char **label) {
    nudges += up ? 1 : 100;
    *label = nudge_reply == METER_NUDGE_SENT ? "200k\xCE\xA9" : NULL;
    return nudge_reply;
}
void meter_hold(bool on) { meterfmt_session_hold(&ses, on); }
bool meter_rel(bool on) { return meterfmt_session_rel(&ses, on); }
void meter_clear_stats(void) { meterfmt_session_clear_stats(&ses); }
void meter_autohold(bool on) { meterfmt_session_autohold(&ses, on); }
void meter_autohold_release(void) { meterfmt_session_autohold_release(&ses); }
void meter_set_diode_beep(bool on) { (void)on; }
bool meter_diode_beep(void) { return false; }

// --- helpers -----------------------------------------------------------------------------------------------------
static struct meter_trend trend_store;

static void pass(uint32_t ms) {  // the main loop for MS
    for (uint32_t i = 0; i < ms; i++) {
        now++;
        beep_poll(now);
        meter_ui_tick(now);
        meter_ui_poll(now);
    }
}

// A reading of F: COUNT with DECIMALS in UNIT, or OL
static void feed_as(enum meter_func f, const char *unit, double scale, int count, int decimals, bool ol) {
    if (target != f) meter_select(f, true), current_selects = 0;
    memset(&newest, 0, sizeof newest);
    newest.valid = true;
    newest.func = f;
    newest.ac = f == METER_ACV || f == METER_ACMV || f == METER_ACA || f == METER_ACMA;
    newest.unit = unit;
    newest.scale = scale;
    newest.decimals = (uint8_t)decimals;
    newest.ol = ol;
    newest.value = ol ? 0 : count * scale / pow(10, decimals);
    newest.range_label = "20V";
    if (ol) strcpy(newest.text, "OL");
    else meterfmt_fixed(newest.text, sizeof newest.text, newest.value / scale, decimals);
    seq++;
    meterfmt_session_feed(&ses, &newest);
    pass(100);
}
static void volts(int count) { feed_as(METER_DCV, "V", 1, count, 3, false); }  // thousandths
static void mv(int count) { feed_as(METER_DCMV, "mV", 1e-3, count, 2, false); }

static const char *folder;
static uint8_t frame[GFX_FRAME_BYTES];
static void shot(const char *name) {
    if (!folder) return;
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ppm", folder, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6 640 480 255\n");
    for (int y = 0; y < 480; y++) {
        for (int x = 0; x < 640; x++) {
            uint16_t c = gfx_rgb565(gfx_get(x / 2, y / 2));
            const uint8_t rgb[3] = {(uint8_t)(c >> 11 << 3), (uint8_t)(c >> 5 << 2), (uint8_t)(c << 3)};
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
}

static float trend_last(void) { return trend_store.n ? trend_store.hi[(trend_store.first + trend_store.n - 1U) % METER_TREND_N] : NAN; }

// --- the clamp ---------------------------------------------------------------------------------------------------
static void clamp(void) {
    meter_ui_set_trend_span(METER_SPAN_10S);
    meter_ui_show_trend(true);
    mv(12345);
    CHECK(!strcmp(view.reading, "123.45") && !strcmp(view.unit, "mV") && !strcmp(view.func, "DC mV") && !view.clamp[0]);
    CHECK(fabsf(trend_last() - 0.12345f) < 1e-6f);

    meter_ui_set_setting(UI_METER_CLAMP, 1);  // 10 mV/A
    pass(100);
    CHECK(!strcmp(view.reading, "12.345") && !strcmp(view.unit, "A") && !strcmp(view.func, "CLAMP DC") && !strcmp(view.clamp, "10mV/A"));
    CHECK(!view.current && !view.jack && target == METER_DCMV);  // never as if the current jack were in use
    CHECK(!strcmp(view.min, "12.345") && !strcmp(view.max, "12.345") && !strcmp(view.avg, "12.345"));
    CHECK(trend_store.n <= 3 && fabsf(trend_last() - 12.345f) < 1e-4f && !strcmp(view.trend.unit, "A"));  // started again, in amperes
    mv(10000);
    CHECK(!strcmp(view.min, "10.000") && !strcmp(view.max, "12.345"));
    shot("clamp-trend");
    meter_ui_show_trend(false);

    meter_ui_set_setting(UI_METER_CLAMP_PRESET, 3);  // another factor: the statistics follow, the trend starts again
    pass(100);
    CHECK(!strcmp(view.reading, "1.0000") && !strcmp(view.max, "1.2345") && !strcmp(view.clamp, "100mV/A"));
    CHECK(trend_store.n <= 3 && fabsf(trend_last() - 1.0f) < 1e-5f);
    meter_ui_set_setting(UI_METER_CLAMP_PRESET, 0);  // Custom keeps the factor
    CHECK(meter_ui_clamp_factor() == 10000);
    meter_ui_set_setting(UI_METER_CLAMP_FACTOR, 5);  // out of range
    CHECK(meter_ui_clamp_factor() == 10000);

    // Relative and hold work on it
    meter_rel(true);
    mv(10100);
    CHECK(!strcmp(view.reading, "0.0100") && view.rel && !strcmp(view.rel_ref, "1.000A"));
    meter_rel(false);

    // dBm would be of the clamp's own voltage: left out. The voltage warning still goes by the volts
    meter_ui_set_dbm_ref(1);
    feed_as(METER_ACV, "V", 1, 10000, 2, false);
    CHECK(!strcmp(view.func, "CLAMP AC") && !strcmp(view.reading, "1000.0") && !view.dbm[0] && view.hv);
    shot("clamp-hv");
    feed_as(METER_ACV, "V", 1, 1000, 2, false);
    CHECK(!view.hv && !strcmp(view.reading, "100.0"));
    meter_ui_set_clamp(false);
    pass(100);
    CHECK(view.dbm[0] && !strcmp(view.func, "AC V") && !strcmp(view.reading, "10.00"));
    meter_ui_set_dbm_ref(0);
    meter_ui_set_clamp(true);

    // No other function is touched, a current one least of all
    feed_as(METER_OHM, UI_OHM, 1, 1000, 1, false);
    CHECK(!strcmp(view.reading, "100.0") && !strcmp(view.func, "RES") && !view.clamp[0] && meter_ui_clamp_in(METER_OHM) == 0);
    feed_as(METER_DCMA, "mA", 1e-3, 1234, 2, false);
    CHECK(!strcmp(view.reading, "12.34") && !strcmp(view.func, "DC mA") && !view.clamp[0] && view.current && view.jack);
    feed_as(METER_DCMV, "mV", 1e-3, 0, 2, true);
    CHECK(view.ol && !strcmp(view.reading, "OL") && !strcmp(view.unit, "A"));
    CHECK(meter_ui_clamp_in(METER_DCMV) == 10000 && meter_ui_clamp_in(METER_DCA) == 0 && meter_ui_clamp_in(METER_FREQ) == 0);
    meter_ui_set_clamp_factor(0);  // as settings.c gives one it can't take
    CHECK(meter_ui_clamp_factor() == METERCLAMP_DEFAULT);
    meter_ui_set_clamp(false);
    CHECK(current_selects == 0);
}

// --- the limit alarm ---------------------------------------------------------------------------------------------
static void set_alarm(int mode, int unit, int32_t high, int32_t low) {
    meter_ui_set_alarm_settings(&(struct meteralarm){high, low, (uint8_t)mode, (uint8_t)unit});
}

// Beep patterns' starts in MS: each is three sounds
static int beeps_in(uint32_t ms) {
    sounds = 0;
    pass(ms);
    return sounds;
}

static void alarm(void) {
    meter_ui_set_hv_volts(false, 60);
    set_alarm(METERALARM_OFF, 0, 5000, 0);
    volts(12345);
    CHECK(view.alarm == METERALARM_IDLE && beeps_in(5000) == 0);
    CHECK(!meter_ui_alarm_watching());  // Auto off waits only while it watches
    set_alarm(METERALARM_ABOVE, 0, 5000, 0);
    volts(4900);
    CHECK(view.alarm == METERALARM_WATCH && beeps_in(5000) == 0);
    CHECK(meter_ui_alarm_watching());
    mode = MODE_SCOPE;
    CHECK(!meter_ui_alarm_watching());  // off the meter screen nothing does
    mode = MODE_METER;
    shot("alarm-watch");
    sounds = 0;
    volts(5100);
    CHECK(view.alarm == METERALARM_HIGH && sounds > 0 && meter_ui_alarm_watching());  // at once
    pass(300);
    CHECK(sounds == 3 && !buzzer && beeps_in(2500) == 0 && beeps_in(1000) == 3 && !buzzer);  // no held tone; again after 3 s
    CHECK(beeps_in(30000) == 30);
    shot("alarm-high");
    volts(4996);
    CHECK(view.alarm == METERALARM_HIGH);  // within the hysteresis
    volts(4900);
    CHECK(view.alarm == METERALARM_WATCH && beeps_in(5000) == 0);

    // Another sound plays: the alarm waits for its end
    static const uint16_t tone[] = {1200};
    beep_play(tone, 1, now);
    volts(5100);
    pass(1000);
    CHECK(view.alarm == METERALARM_HIGH && buzzer);
    sounds = 0;
    pass(500);
    CHECK(sounds == 3 && !buzzer);

    // Held, by hand or by auto hold: paused; a lost link, no reading: no alarm
    meter_hold(true);
    CHECK(beeps_in(5000) == 0 && view.alarm == METERALARM_PAUSED && !meter_ui_alarm_watching());
    meter_hold(false);
    ses.held = true;
    CHECK(beeps_in(5000) == 0 && view.alarm == METERALARM_PAUSED);
    ses.held = false;
    CHECK(beeps_in(500) == 3 && view.alarm == METERALARM_HIGH);
    link = METER_LINK_DOWN;
    CHECK(beeps_in(5000) == 0 && view.alarm == METERALARM_WATCH);
    link = METER_LINK_OK;
    feed_as(METER_DCV, "V", 1, 0, 3, true);  // past the range is past the limit
    CHECK(view.alarm == METERALARM_HIGH && beeps_in(5000) > 0 && !view.toast[0]);
    link = METER_LINK_DOWN;
    CHECK(beeps_in(5000) == 0 && view.alarm == METERALARM_WATCH);
    link = METER_LINK_OK;
    volts(4900);
    CHECK(view.alarm == METERALARM_WATCH && beeps_in(5000) == 0 && !view.toast[0]);

    // Another quantity: paused, said once; back in volts, mV too, it goes on
    feed_as(METER_OHM, "k" UI_OHM, 1e3, 99999, 1, false);
    CHECK(view.alarm == METERALARM_PAUSED && !strcmp(view.toast, "Alarm paused: set in V"));
    shot("alarm-paused");
    CHECK(beeps_in(5000) == 0 && !view.toast[0]);
    feed_as(METER_CONT, UI_OHM, 1, 99999, 1, false);
    CHECK(view.alarm == METERALARM_PAUSED && !view.toast[0]);
    set_alarm(METERALARM_ABOVE, 1, 100000, 0);  // 100 mV
    feed_as(METER_DIODE, "V", 1, 5832, 4, false);  // volts, but with beeps of its own
    CHECK(beeps_in(2000) == 0 && view.alarm == METERALARM_PAUSED);
    mv(12345);
    CHECK(view.alarm == METERALARM_HIGH);
    volts(90);
    CHECK(view.alarm == METERALARM_WATCH);

    // Relative: on the difference shown
    volts(5000);
    CHECK(view.alarm == METERALARM_HIGH);
    meter_rel(true);
    volts(5050);
    CHECK(view.alarm == METERALARM_WATCH && !strcmp(view.reading, "0.050"));
    volts(5200);
    CHECK(view.alarm == METERALARM_HIGH && !strcmp(view.reading, "0.200"));
    meter_rel(false);

    // The clamp: volts' limits pause, amperes' judge what it shows
    meter_ui_set_clamp_factor(10000);
    meter_ui_set_clamp(true);
    volts(1500);  // 15.00 A
    CHECK(view.alarm == METERALARM_PAUSED && !strcmp(view.reading, "15.00"));
    set_alarm(METERALARM_ABOVE, 2, 10000, 0);
    volts(1500);
    CHECK(view.alarm == METERALARM_HIGH && !view.current);
    volts(950);
    CHECK(view.alarm == METERALARM_WATCH);
    meter_ui_set_clamp(false);
    meter_ui_set_clamp_factor(0);

    // The loop: its scaled value when that is in the digits, else the current
    struct meterloop lp = METERLOOP_DEFAULT;
    lp.flags = METERLOOP_F_SCALED;
    meter_ui_set_loop_settings(&lp);
    set_alarm(METERALARM_OUTSIDE, 11, 80000, 20000);  // 20 to 80 %
    feed_as(METER_DCMA, "mA", 1e-3, 1200, 2, false);
    meter_ui_set_loop(true);
    pass(100);
    CHECK(view.alarm == METERALARM_WATCH && !strcmp(view.reading, "50.0"));
    feed_as(METER_DCMA, "mA", 1e-3, 1800, 2, false);
    CHECK(view.alarm == METERALARM_HIGH && !strcmp(view.reading, "87.5") && view.current);
    shot("alarm-loop");
    feed_as(METER_DCMA, "mA", 1e-3, 500, 2, false);
    CHECK(view.alarm == METERALARM_LOW);
    lp.flags = 0;
    meter_ui_set_loop_settings(&lp);
    pass(100);
    CHECK(view.alarm == METERALARM_PAUSED);
    set_alarm(METERALARM_BELOW, 3, 0, 6000);  // 6 mA
    pass(100);
    CHECK(view.alarm == METERALARM_LOW);

    // The voltage warning keeps the reading's colour; both marks show
    set_alarm(METERALARM_ABOVE, 0, 50000, 0);
    volts(70000);
    pass(100);
    CHECK(view.alarm == METERALARM_HIGH && view.hv && view.hv_colour == UI_RED);
    shot("alarm-hv");
    meter_ui_set_hv_on(false);
    pass(100);
    CHECK(!view.hv && view.alarm == METERALARM_HIGH);
    meter_ui_set_hv_on(true);

    // The menu's rows; a value it can't take leaves the alarm as it is, an invalid setting turns it off
    meter_ui_set_setting(UI_METER_ALARM, METERALARM_OUTSIDE);
    meter_ui_set_setting(UI_METER_ALARM_UNIT, 5);
    meter_ui_set_setting(UI_METER_ALARM_HIGH, -7);
    meter_ui_set_setting(UI_METER_ALARM_LOW, METERALARM_MAX);
    CHECK(meter_ui_setting(UI_METER_ALARM) == METERALARM_OUTSIDE && meter_ui_setting(UI_METER_ALARM_UNIT) == 5 &&
          meter_ui_setting(UI_METER_ALARM_HIGH) == -7 && meter_ui_setting(UI_METER_ALARM_LOW) == METERALARM_MAX);
    meter_ui_set_setting(UI_METER_ALARM_LOW, METERALARM_MAX + 1);
    CHECK(meter_ui_setting(UI_METER_ALARM_LOW) == METERALARM_MAX);
    set_alarm(METERALARM_ABOVE, METERALARM_UNITS, 1, 1);
    CHECK(meter_ui_setting(UI_METER_ALARM) == METERALARM_OFF && meter_ui_setting(UI_METER_ALARM_HIGH) == 0);
    pass(100);
    CHECK(view.alarm == METERALARM_IDLE && beeps_in(5000) == 0 && current_selects == 0);
}

// --- the soft keys' texts -----------------------------------------------------------------------------------------
static void key_texts(void) {  // each fits its card, in every function
    static const struct { enum meter_func f; const char *unit; } t[] = {{METER_DCV, "V"}, {METER_OHM, UI_OHM}, {METER_DCA, "A"}, {METER_DCMA, "mA"}};
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        feed_as(t[i].f, t[i].unit, 1, 1000, 3, false);
        for (int k = 0; k < 4; k++) {
            const char *v = view.key_value[k];
            CHECK(gfx_text_width(v, ui_card_value_font(v)) <= UI_KEY_W - 6);
            if (gfx_text_width(v, ui_card_value_font(v)) > UI_KEY_W - 6) printf("  %s: %d\n", v, gfx_text_width(v, ui_card_value_font(v)));
        }
    }
}

// --- the live reading beside a held one, the alarm's limits --------------------------------------------------------
static bool live_is(const char *s) { return !strcmp(view.live, s); }

static void state_row_texts(void) {
    set_alarm(METERALARM_OFF, 0, 0, 0);
    meter_ui_show_trend(false);
    volts(12345);
    CHECK(live_is("") && !view.limits[0]);  // nothing held or watched

    // Hold: the digits stay, the live reading goes on, in their unit
    meter_hold(true);
    volts(12351);
    CHECK(!strcmp(view.reading, "12.345") && live_is("12.351"));
    volts(-1);
    CHECK(live_is("-0.001"));
    feed_as(METER_DCV, "V", 1, 1234, 1, false);  // a coarser range
    CHECK(live_is("123.4"));
    feed_as(METER_DCV, "V", 1, 0, 3, true);
    CHECK(live_is("OL"));
    volts(12351);
    newest.valid = false;  // a frame that is no reading
    pass(100);
    CHECK(live_is(""));
    newest.valid = true;
    link = METER_LINK_DOWN;
    pass(100);
    CHECK(live_is("") && view.hold);
    link = METER_LINK_OK;
    newest.func = METER_ACV;  // another function's
    pass(100);
    CHECK(live_is(""));
    newest.func = METER_DCV;
    meter_ui_show_trend(true);  // no colour runs for it there
    pass(100);
    CHECK(live_is("") && view.hold);
    meter_ui_show_trend(false);
    pass(100);
    CHECK(live_is("12.351"));
    meter_ui_set_debug(true);  // nor with the debug line
    pass(100);
    CHECK(live_is(""));
    meter_ui_set_debug(false);
    pass(100);
    CHECK(live_is("12.351"));
    draws = 0;
    pass(1000);
    CHECK(draws == 0);  // the same frame again: nothing to draw
    struct meter_session kept = ses;
    pass(100);
    CHECK(!memcmp(&kept, &ses, sizeof ses));  // the session itself isn't fed

    // With relative: as the digits have it
    meter_hold(false);
    volts(12000);
    meter_rel(true);
    volts(12060);
    CHECK(!strcmp(view.reading, "0.060") && live_is(""));
    meter_hold(true);
    volts(11940);
    CHECK(!strcmp(view.reading, "0.060") && live_is("-0.060") && !strcmp(view.rel_ref, "12.00V"));
    meter_rel(false);
    meter_hold(false);

    // Ohms: another prefix, so its unit
    feed_as(METER_OHM, "kOHM", 1e3, 9862, 1, false);
    meter_hold(true);
    feed_as(METER_OHM, "MOHM", 1e6, 1234, 3, false);
    CHECK(live_is("1.234M" UI_OHM));
    feed_as(METER_OHM, "OHM", 1, 1000, 1, false);
    CHECK(live_is("100.0" UI_OHM));

    // The clamp's amperes
    meter_ui_set_clamp(true);  // 10 mV/A
    mv(12345);
    meter_hold(true);
    mv(12445);
    CHECK(!strcmp(view.reading, "12.345") && live_is("12.445"));
    meter_ui_set_clamp(false);

    // Auto hold in current: no selection of ours, no jack or band lost
    feed_as(METER_DCMA, "mA", 1e-3, 5120, 2, false);
    meter_autohold(true);
    for (int i = 0; i < 12 && !ses.held; i++) meterfmt_session_feed_auto(&ses, &newest, now), pass(100);
    CHECK(ses.held && view.held && view.current && view.jack);
    newest.value = 51.23e-3, strcpy(newest.text, "51.23"), seq++;
    meterfmt_session_feed_auto(&ses, &newest, now);
    pass(100);
    CHECK(!strcmp(view.reading, "51.20") && live_is("51.23"));
    meter_autohold(false);
    pass(100);
    CHECK(live_is(""));

    // The loop with its value in the digits
    struct meterloop lp = METERLOOP_DEFAULT;
    lp.flags = METERLOOP_F_SCALED;
    meter_ui_set_loop_settings(&lp);
    meter_ui_set_loop(true);
    feed_as(METER_DCMA, "mA", 1e-3, 1200, 2, false);
    meter_hold(true);
    feed_as(METER_DCMA, "mA", 1e-3, 1208, 2, false);
    CHECK(!strcmp(view.reading, "50.0") && live_is("50.5"));
    feed_as(METER_DCMA, "mA", 1e-3, 2, 2, false);  // OPEN: no value
    CHECK(live_is("0.02mA"));

    // A row without room for it (auto hold beside the loop's text): not in the view, so nothing is drawn for it
    ses.hold = false, ses.autohold = ses.held = true;
    lp.flags = 0;
    meter_ui_set_loop_settings(&lp);
    for (int i = 0; i < 10; i++) {
        if (i == 1) draws = 0;  // the value before the first was short enough
        newest.value = (12 + i) * 1e-3, meterfmt_fixed(newest.text, sizeof newest.text, 12 + i, 2), seq++;
        pass(100);
    }
    CHECK(draws == 0 && live_is("") && view.held && view.loop[0]);
    ses.held = ses.autohold = false;
    meter_ui_set_loop(false);

    // The limits: trimmed, in order, the unit once; none while held
    static const struct { int mode, unit; int32_t high, low; const char *text; } al[] = {
        {METERALARM_ABOVE, 0, 5000, 1, ">5V"}, {METERALARM_BELOW, 1, 1, -250, "<-0.25mV"}, {METERALARM_OUTSIDE, 0, 12600, 11500, "<11.5 >12.6V"},
        {METERALARM_OUTSIDE, 0, 0, 10000, "<0 >10V"}, {METERALARM_OUTSIDE, 5, METERALARM_MAX, -METERALARM_MAX, "<-99999.999 >99999.999k" UI_OHM},
        {METERALARM_ABOVE, 11, 80000, 0, ">80%"}};
    volts(12000);
    for (unsigned i = 0; i < sizeof al / sizeof al[0]; i++) {
        set_alarm(al[i].mode, al[i].unit, al[i].high, al[i].low);
        pass(100);
        CHECK(!strcmp(view.limits, al[i].text));
        meter_ui_set_debug(true);
        pass(100);
        CHECK(!view.limits[0]);
        meter_ui_set_debug(false);
        meter_hold(true);
        pass(100);
        CHECK(!view.limits[0] && view.alarm == METERALARM_PAUSED);
        meter_hold(false);
    }
    set_alarm(METERALARM_OFF, 0, 0, 0);
    pass(3000);
    CHECK(!view.limits[0] && current_selects == 0);
}

// --- the statistics' texts ---------------------------------------------------------------------------------------
static void stat_texts(void) {
    static const struct { double value, scale; int decimals; enum meter_base base; const char *text; } t[] = {
        {12.345, 1, 3, BASE_V, "12.345"}, {-0.1888, 1, 4, BASE_V, "-0.1888"}, {0, 1e-3, 2, BASE_V, "0.00"}, {230, 1, 3, BASE_V, "230.00"},
        {-1000, 1, 4, BASE_V, "-1000.0"}, {99999.6, 1, 1, BASE_OHM, "100k" UI_OHM}, {4.709e6, 1, 1, BASE_OHM, "4.71M" UI_OHM},
        {-20e6, 1, 1, BASE_OHM, "-20M" UI_OHM}, {-88.8e6, 1, 1, BASE_OHM, "-89M" UI_OHM}, {1.4998e6, 1, 2, BASE_HZ, "1.5MHz"},
        {2.13e-3, 1e-9, 3, BASE_F, "2.13mF"}, {19.6e6, 1e3, 1, BASE_OHM, "19600"}};
    struct meter_session s = {.n = 1, .have = true};
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        char b[16];
        s.last.scale = t[i].scale, s.last.decimals = (uint8_t)t[i].decimals;
        stat(b, sizeof b, t[i].value, &s, t[i].base);
        CHECK(!strcmp(b, t[i].text));
        if (strcmp(b, t[i].text)) printf("  %s, not %s\n", b, t[i].text);
    }
    // The widest any value from 1e-12 to 1e9 gets in any unit, against the places meter_screen.c stats has
    for (int base = BASE_V; base <= BASE_HZ; base++) {
        for (int e = -9; e <= 6; e += 3) {
            for (int k = 0; k < 2 * 21 * 9; k++) {
                char b[16];
                double v = (k % 9 + 1) * 1.111 * pow(10, k / 9 % 21 - 12);
                s.last.scale = pow(10, e), s.last.decimals = (uint8_t)(k % 4 + 1);
                if (v / s.last.scale > 2.2e9 || (base == BASE_HZ && v > 9e7)) continue;  // no such frequency
                stat(b, sizeof b, k / 189 ? -v : v, &s, (enum meter_base)base);
                CHECK(gfx_text_width(b, &font_medium) <= 56 && gfx_text_width(b, &font_small) <= 50);
                if (gfx_text_width(b, &font_medium) > 56 || gfx_text_width(b, &font_small) > 50) printf("  %s: %d, %d\n", b, gfx_text_width(b, &font_medium), gfx_text_width(b, &font_small));
            }
        }
    }
}

// --- the battery test ------------------------------------------------------------------------------------------
static void settle_on(int count) {  // past battest.h's steady time
    for (int i = 0; i < 7; i++) volts(count);
}

// Settings > Battery test: System, then F1
static void start_battery(void) {
    meter_ui_key(KEY_SYSTEM, now), meter_ui_key(KEY_F1, now);
    CHECK(meter_ui_state() == 0);  // the menu is gone
}

static void battery(void) {
    current_selects = 0;
    feed_as(METER_OHM, UI_OHM, 1, 1000, 1, false);
    CHECK(!strcmp(view.key_title[3], "mV") && view.key_sel == 1 && !view.batt);
    autoranges = 0;
    start_battery();
    pass(100);
    CHECK(target == METER_DCV && view.batt == BATTEST_WAIT + 1 && !view.batt_volts[0] && view.key_sel == -1 && !strcmp(view.func, "BATTERY"));
    shot("battery-wait");
    volts(760);  // on the way up: nothing yet
    CHECK(view.batt == BATTEST_WAIT + 1);
    settle_on(1583);
    CHECK(view.batt == BATTEST_GOOD + 1 && !strcmp(view.batt_volts, "1.58 V") && view.batt_percent == 100);
    shot("battery-good");
    settle_on(1250);
    CHECK(view.batt == BATTEST_LOW + 1 && !strcmp(view.batt_volts, "1.25 V"));
    settle_on(-1500);
    CHECK(view.batt == BATTEST_REVERSED + 1 && !strcmp(view.batt_volts, "-1.50 V"));
    settle_on(3950);
    CHECK(view.batt == BATTEST_GOOD + 1 && !strcmp(view.batt_kind, "Li-ion 18650") && !strcmp(view.batt_volts, "3.95 V"));
    shot("battery-18650");
    settle_on(70000);  // still the volts input: the voltage warning stays
    CHECK(view.batt == BATTEST_HIGH + 1 && view.hv);
    for (int i = 0; i < 7; i++) feed_as(METER_DCV, "V", 1, 0, 3, true);
    CHECK(view.batt == BATTEST_HIGH + 1 && !strcmp(view.batt_volts, "OL"));

    // Keys without a meaning in it do nothing; the meter chip gone, it waits
    settle_on(1583);
    meter_ui_key(KEY_PLAY, now), meter_ui_key(KEY_TRIG, now), meter_ui_key(KEY_DOWN, now), meter_ui_key(KEY_AUTO, now);
    meter_ui_hold(KEY_TRIG, now);
    pass(100);
    CHECK(view.batt == BATTEST_GOOD + 1 && !ses.hold && !ses.rel && !ses.autohold && !meter_ui_trend_shown());
    link = METER_LINK_DOWN;
    pass(100);
    CHECK(view.batt == BATTEST_WAIT + 1);
    link = METER_LINK_OK;

    // F1 and Back give DC V's own screen; back in the test an old reading isn't taken for a cell
    static const int leave[] = {KEY_F1, KEY_BACK};
    for (int i = 0; i < 2; i++) {
        meter_ui_key(leave[i], now);
        pass(100);
        CHECK(target == METER_DCV && !view.batt && !strcmp(view.func, "DC V") && view.key_sel == 0);
        volts(1583);
        autoranges = 0;
        start_battery();
        pass(500);
        CHECK(view.batt == BATTEST_WAIT + 1 && autoranges == 1);  // the frames here say manual
    }

    // F2 to F4 leave it for their groups, as from DC V
    static const struct {
        int key;
        enum meter_func f;
    } groups[] = {{KEY_F2, METER_OHM}, {KEY_F4, METER_DCMV}, {KEY_F3, METER_DCA}};
    for (int i = 0; i < 3; i++) {
        meter_ui_set_battery(false);
        start_battery();
        CHECK(meter_ui_battery() && target == METER_DCV);
        CHECK(current_selects == 0);
        meter_ui_key(groups[i].key, now);
        pass(100);
        CHECK(target == groups[i].f && !view.batt && view.key_sel == groups[i].key - KEY_F1);
        CHECK(!meter_ui_set_battery(true) && !meter_ui_battery());  // only on DC V
    }

    // From every current function and the loop the menu's row leaves current; the keys there are FreeHDS's
    static const struct {
        int key;
        enum meter_func f;
        const char *tag;
        int sel;
    } amps[] = {{KEY_F3, METER_DCA, "DC A", 2}, {KEY_F3, METER_ACA, "AC A", 2}, {KEY_F4, METER_DCMA, "DC mA", 3},
                {KEY_F4, METER_ACMA, "AC mA", 3}, {KEY_F4, METER_DCMA, "4-20mA", 3}};
    for (int steps = 1; steps <= 5; steps++) {
        meter_ui_key(KEY_F1, now);
        for (int i = 0; i < steps; i++) {
            meter_ui_key(amps[i].key, now);
            pass(100);
            CHECK(target == amps[i].f && !strcmp(view.func, amps[i].tag) && view.key_sel == amps[i].sel && view.current);
            CHECK(!strcmp(view.key_title[3], "mA") && meter_ui_loop() == (i == 4) && !view.batt);
        }
        start_battery();
        pass(100);
        CHECK(target == METER_DCV && view.batt == BATTEST_WAIT + 1 && !view.current && !meter_ui_loop());
    }
}

// --- redraws -----------------------------------------------------------------------------------------------------
// Frames of COUNT thousandths of a volt every 50 ms, as U15 sends them, for MS; returns the screens drawn
static int stream(int count_, uint32_t ms) {
    draws = 0;
    for (uint32_t t = 0; t < ms; t += 50) {
        newest.value = count_ / 1000.0;
        meterfmt_fixed(newest.text, sizeof newest.text, newest.value, 3);
        seq++;
        meterfmt_session_feed(&ses, &newest);
        pass(50);
    }
    return draws;
}

static void redraws(void) {
    meter_ui_set_hv_volts(false, 60);
    meter_ui_lend(NULL);  // the trend view, whose row has room for N, without the trend's own redraws
    meter_ui_show_trend(true);
    meter_clear_stats();
    volts(1234);
    pass(3000);  // no toast left
    stream(1234, 1000);
    int n = stream(1234, 10000);  // 200 frames of one reading: N alone, twice a second
    CHECK(n >= 18 && n <= 20);
    CHECK(ses.n - view.n <= 11);
    draws = 0;
    pass(3000);  // no frames: nothing after N's last
    CHECK(draws <= 1 && view.n == ses.n);

    // The statistics cleared, and the first reading after: at once
    stream(1234, 200);
    draws = 0;
    meter_clear_stats();
    pass(60);
    CHECK(draws == 1 && view.n == 0 && !strcmp(view.min, "----"));
    CHECK(stream(1234, 50) == 1 && view.n == 1 && !strcmp(view.min, "1.234"));
    stream(1234, 1000);
    draws = 0;
    meter_clear_stats();
    meterfmt_session_feed(&ses, &newest);  // 0 never seen: the smaller count is enough
    pass(60);
    CHECK(draws == 1 && view.n == 1);

    // The big view has no N: no redraw at all, and N back at once with the trend
    meter_ui_show_trend(false);
    meter_clear_stats();
    stream(12345, 1000);
    CHECK(stream(12345, 10000) == 0 && view.n && view.n != ses.n);
    draws = 0;
    meter_ui_show_trend(true);
    pass(60);
    CHECK(draws == 1 && view.n == ses.n);
    meter_ui_show_trend(false);
    meter_clear_stats();

    // What the screen says otherwise is drawn with the frame that changes it
    stream(1234, 1000);
    for (int i = 0; i < 10; i++) CHECK(stream(1235 + i, 50) == 1 && !strcmp(view.reading, ses.text) && !strcmp(view.max, ses.text));
    CHECK(stream(70000, 100) >= 1 && view.hv);  // two frames past the limit
    stream(1234, 1000);
    CHECK(!view.hv);
    set_alarm(METERALARM_ABOVE, 0, 5000, 0);
    stream(1234, 1000);
    CHECK(view.alarm == METERALARM_WATCH);
    CHECK(stream(5100, 50) == 1 && view.alarm == METERALARM_HIGH);
    set_alarm(METERALARM_OFF, 0, 5000, 0);
    stream(5100, 1000);
    draws = 0;
    meter_hold(true);
    pass(60);
    CHECK(draws >= 1 && view.hold);
    meter_hold(false);
    meter_ui_lend(&trend_store);
    meter_ui_set_trend_span(METER_SPAN_10S);
    meter_ui_show_trend(true);
    stream(1234, 1000);
    draws = 0;
    uint32_t at = view.trend_seq;
    stream(1234, 1000);
    CHECK(view.trend_seq != at && draws >= (int)(view.trend_seq - at < 18 ? view.trend_seq - at : 18));
    meter_ui_show_trend(false);
    CHECK(current_selects == 0);
}

// HOR changes the view, Up and Down the range, Left and Right the trend's span and only where the trend shows
static void view_keys(void) {
    pass(3000);
    meter_ui_show_trend(false);
    meter_ui_set_trend_span(METER_SPAN_1MIN);
    volts(1234);
    for (int in_trend = 0; in_trend < 2; in_trend++) {
        CHECK(meter_ui_trend_shown() == in_trend);
        nudges = 0;
        nudge_reply = METER_NUDGE_SENT;
        meter_ui_key(KEY_UP, now), pass(100);
        CHECK(nudges == 1 && !strcmp(view.toast, "Range 200k" UI_OHM));
        shot(in_trend ? "range-trend" : "range-big");
        meter_ui_key(KEY_DOWN, now), pass(100);
        CHECK(nudges == 101 && meter_ui_trend_shown() == in_trend);
        nudge_reply = METER_NUDGE_END;
        meter_ui_key(KEY_UP, now), pass(100);
        CHECK(!strcmp(view.toast, "Highest range"));
        meter_ui_key(KEY_DOWN, now), pass(100);
        CHECK(!strcmp(view.toast, "Lowest range"));
        nudge_reply = METER_NUDGE_NONE;
        meter_ui_key(KEY_UP, now), pass(100);
        CHECK(!strcmp(view.toast, "No ranges here"));
        pass(3000);
        nudge_reply = METER_NUDGE_BUSY;
        meter_ui_key(KEY_UP, now), pass(100);
        CHECK(!view.toast[0]);
        meter_ui_key(KEY_HOR, now), pass(100);
        CHECK(meter_ui_trend_shown() == !in_trend && !view.toast[0]);
        if (!in_trend) continue;
        meter_ui_key(KEY_LEFT, now), meter_ui_key(KEY_RIGHT, now), meter_ui_key(KEY_RIGHT, now), pass(100);  // the big view
        CHECK(!view.toast[0] && meter_ui_trend_span() == METER_SPAN_1MIN);
    }
    meter_ui_key(KEY_HOR, now);
    meter_ui_key(KEY_RIGHT, now), pass(100);
    CHECK(meter_ui_trend_span() == METER_SPAN_10MIN && !strcmp(view.toast, "Trend span 10min"));
    shot("span-trend");
    meter_ui_key(KEY_RIGHT, now), meter_ui_key(KEY_RIGHT, now), pass(100);
    CHECK(meter_ui_trend_span() == METER_SPAN_1H && !strcmp(view.toast, "Trend span 1h, limit"));

    // A range chosen by hand clears the statistics, not the trend; Clear, Back and a function change do both
    meter_ui_set_trend_span(METER_SPAN_10S);
    for (int i = 0; i < 20; i++) volts(1234);
    uint32_t n = trend_store.n;
    CHECK(n > 20);
    meterfmt_session_clear_range(&ses);
    pass(100);
    CHECK(ses.n == 0 && trend_store.n >= n);
    volts(1300);
    CHECK(ses.n == 1 && trend_store.n >= n);
    meter_clear_stats();
    pass(60);
    CHECK(trend_store.n < 5);
    for (int i = 0; i < 20; i++) volts(1234);
    meterfmt_session_clear_range(&ses);
    pass(100);
    mv(1234);
    CHECK(trend_store.n < 10);
    for (int i = 0; i < 20; i++) mv(1234);
    meter_ui_key(KEY_BACK, now), pass(60);
    CHECK(trend_store.n < 5);
    meter_ui_show_trend(false);
}

int main(int argc, char **argv) {
    folder = argc > 1 ? argv[1] : NULL;
    gfx_init(frame);
    meterfmt_session_reset(&ses, METER_FUNC_COUNT);
    meter_ui_enter(now);
    meter_ui_show_trend(true);  // its place not free yet: the screen is drawn, the trend empty, its keys harmless
    pass(100);
    meter_ui_key(KEY_LEFT, now), meter_ui_key(KEY_RIGHT, now), meter_ui_key(KEY_BACK, now);
    pass(100);
    CHECK(view.trend.n == 0 && !view.trend.lo && view.trend.slots == METER_TREND_N);
    meter_ui_lend(&trend_store);
    pass(100);
    CHECK(view.trend.lo == trend_store.lo);
    meter_ui_show_trend(false);
    clamp();
    alarm();
    battery();
    key_texts();
    state_row_texts();
    stat_texts();
    redraws();
    view_keys();
    printf("meter_ui: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
