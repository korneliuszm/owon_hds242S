// settings.c's Acquire block under stock's gateware (real scope.c on a fake FPGA, the settings ring in RAM): a stored
// Hi-res that stock can't apply is kept while the mode stays, and given up for good once another mode is picked, so
// Sample, Peak, Sample stores Sample (review of 87afb7f9: Hi-res came back). The other modules are stubbed.
// Built with GW_HARNESS (ctest gw_settings): the trigger block under our gateware's Verilated core, applied through
// scope.c's setters into its registers and collected back unchanged, then changes stored (review of 3b7d0776).
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "beep.h"
#include "dataflash.h"
#include "decode_scpi.h"
#include "deepread.h"
#include "dflash_report.h"
#include "gen.h"
#include "genwave.h"
#include "logs_app.h"
#include "meter.h"
#include "meter_ui.h"
#include "meteralarm.h"
#include "meterclamp.h"
#include "meterloop.h"
#include "mlog.h"
#include "modes.h"
#include "powermgr.h"
#include "refs_app.h"
#include "scheme.h"
#include "scope.h"
#include "scope_ui.h"
#include "scpi.h"
#include "settings.h"
#include "settings_log.h"
#include "settings_level.h"
#include "settings_record.h"
#include "spi_hw.h"
#include "sysmenu.h"
#include "textwin.h"
#include "timebase.h"
#include "trigout.h"
#include "uart_scpi.h"
#include "usb.h"
#include "vdiv.h"
#include "vfat.h"
#ifdef GW_HARNESS
#include "gw_model.h"
#endif

static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

uint8_t rec_image[0x674];
fake_dwt_t fake_dwt;
fake_coredebug_t fake_coredebug;
static uint32_t now;
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }
#ifdef GW_HARNESS
// Our gateware's core: the scope's time is the model's; settings_poll gets the test's own `now`
uint32_t board_millis(void) { return gw_millis(); }
void fpga_write(uint8_t r, uint16_t v) { gw_write(r, v); }
static uint16_t features = 0xFFFF;  // as an image without some of them has it
uint16_t fpga_read(uint8_t r) { return r == 0x0F ? gw_read(r) & features : gw_read(r); }
#else
// The board and stock's gateware as test_scope_hw's fake answers: ready flags set, no IDs
uint32_t board_millis(void) { return now++; }  // a millisecond a call: stock's waits end
void fpga_write(uint8_t r, uint16_t v) { (void)r, (void)v; }
uint16_t fpga_read(uint8_t r) { return r == 0x3B || r == 0x4E ? 1 : 0; }
#endif
uint32_t rcu_ck_sys(void) { return 120000000U; }

// The data flash: two 4 KB units of the settings ring in RAM
#define UNIT 4096U
static uint8_t ring[2 * UNIT];
static bool ring_erase(uint32_t a) {
    memset(ring + a, 0xFF, UNIT);
    return true;
}
static bool ring_program(uint32_t a, const void *d, size_t n) {
    for (size_t i = 0; i < n; i++) ring[a + i] &= ((const uint8_t *)d)[i];
    return true;
}
static const struct slog_flash ring_fl = {.mem = ring, .page = UNIT, .erase = ring_erase, .program = ring_program};
static struct df_info info = {.state = DF_READY};
const struct df_bus spi_hw_bus;
void spi_hw_init(void) {}
uint32_t spi_hw_hz(void) { return 0; }
void df_init(const struct df_bus *bus) { (void)bus; }
enum df_state df_open(void) { return DF_READY; }
const struct df_info *df_info(void) { return &info; }
const char *df_state_name(enum df_state s) { return (void)s, "ready"; }
const struct slog_flash *df_ring(void) { return &ring_fl; }
bool df_busy(void) { return false; }
size_t dflash_report(char *buf, size_t cap, const char *store, uint32_t sck_hz) {
    return (void)buf, (void)cap, (void)store, (void)sck_hz, 0;
}

// The other modules at their boot state
void beep_set(bool on) { (void)on; }
bool beep_enabled(void) { return false; }
void beep_stop(void) {}
long gen_amplitude_mv(void) { return 1000; }
int gen_arb(void) { return 0; }
int gen_duty(void) { return 50; }
double gen_freq(void) { return 1000; }
bool gen_is_on(void) { return false; }
enum trigout_err trigout_set(enum trigout_to to) { return (void)to, TRIGOUT_OK; }
unsigned gen_load_ohm(void) { return 0; }
long gen_offset_mv(void) { return 0; }
void gen_output(bool on) { (void)on; }
static enum gen_shape shape_now = GEN_SINE;
bool gen_select_shape(enum gen_shape s) { return shape_now = s, true; }
bool gen_set_amplitude(long mv) { return (void)mv, true; }
bool gen_set_arb(int w) { return (void)w, true; }
bool gen_set_duty(int p) { return (void)p, true; }
bool gen_set_freq(double hz) { return (void)hz, true; }
bool gen_set_load(unsigned ohm) { return (void)ohm, true; }
bool gen_set_offset(long mv) { return (void)mv, true; }
bool gen_set_symmetry(int p) { return (void)p, true; }
enum gen_shape gen_shape_now(void) { return shape_now; }
int gen_symmetry(void) { return 50; }
static struct gentime times[2] = {{9000, GENTIME_MS}, {1000, GENTIME_MS}};
bool gen_set_time(bool high, struct gentime t) { return times[high] = t, true; }
struct gentime gen_time(bool high) { return times[high]; }
const char *const genwave_names[] = {"sine", 0};
unsigned logs_app_interval(void) { return 0; }
void logs_app_set_interval(unsigned i) { (void)i; }
bool meter_diode_beep(void) { return false; }
bool meter_is_current(enum meter_func f) { return (void)f, false; }
enum meter_func meter_saved_func(void) { return METER_DCV; }
void meter_set_diode_beep(bool on) { (void)on; }
void meter_set_resume(enum meter_func f) { (void)f; }
unsigned meter_ui_dbm_ref(void) { return 0; }
unsigned meter_ui_hv_colour(void) { return 0; }
bool meter_ui_hv_on(void) { return true; }
unsigned meter_ui_hv_volts(bool ac) { return ac ? METER_HV_AC : METER_HV_DC; }
static struct meterloop loop_cfg = METERLOOP_DEFAULT;
const struct meterloop *meter_ui_loop_settings(void) { return &loop_cfg; }
void meter_ui_set_loop_settings(const struct meterloop *c) { loop_cfg = *c; }
static bool clamp_on;
static int32_t clamp_factor = METERCLAMP_DEFAULT;
void meter_ui_set_clamp(bool on) { clamp_on = on; }
int32_t meter_ui_clamp_factor(void) { return clamp_factor; }
void meter_ui_set_clamp_factor(int32_t f) { clamp_factor = f; }
static struct meteralarm alarm_cfg;
const struct meteralarm *meter_ui_alarm_settings(void) { return &alarm_cfg; }
void meter_ui_set_alarm_settings(const struct meteralarm *c) { alarm_cfg = *c; }
bool meter_ui_set_dbm_ref(unsigned r) { return (void)r, true; }
bool meter_ui_set_hv_colour(unsigned c) { return (void)c, true; }
void meter_ui_set_hv_on(bool on) { (void)on; }
bool meter_ui_set_hv_volts(bool ac, unsigned v) { return (void)ac, (void)v, true; }
void meter_ui_set_trend_span(uint8_t s) { (void)s; }
uint8_t meter_ui_trend_span(void) { return METER_SPAN_DEFAULT; }
const char *mlog_interval_name(unsigned i) { return (void)i, "1 s"; }
enum app_mode modes_current(void) { return MODE_SCOPE; }
const char *modes_name(enum app_mode m) { return (void)m, "OSC"; }
int powermgr_autooff(void) { return 0; }
int powermgr_brightness(void) { return 5; }
static int dim_now;
int powermgr_dim(void) { return dim_now; }
void powermgr_set_autooff(int c) { (void)c; }
void powermgr_set_brightness(int l) { (void)l; }
void powermgr_set_dim(int c) { dim_now = c; }
void powermgr_set_wake(int c) { (void)c; }
int powermgr_wake(void) { return 0; }
void refs_app_restore(uint16_t v) { (void)v; }
uint16_t refs_app_state(void) { return 0; }
bool scheme_contrast(void) { return false; }
bool scope_ui_dec_table(void) { return false; }
bool scope_ui_grid(void) { return true; }
bool scope_ui_meas_both(void) { return false; }
void scope_ui_prefs(uint16_t *m, uint8_t *ch, bool *r) { *m = 0, *ch = 1, *r = false; }
void scope_ui_set_dec_table(bool on) { (void)on; }
void scope_ui_set_grid(bool on) { (void)on; }
void scope_ui_set_meas_both(bool on) { (void)on; }
void scope_ui_set_prefs(uint16_t m, uint8_t ch, bool r) { (void)m, (void)ch, (void)r; }
void scope_ui_set_single_save(bool on) { (void)on; }
void scope_ui_set_span_record(bool on) { (void)on; }
bool scope_ui_single_save(void) { return false; }
bool scope_ui_span_record(void) { return false; }
void sysmenu_set_scheme(bool c) { (void)c; }
uint32_t uart_scpi_lines(void) { return 0; }

// decode_scpi.c is the real one, never asked to decode here
int8_t *deep_buffer(void) { return NULL; }
int deep_read_at(int ch, int8_t *dst, uint32_t first, unsigned n) { return (void)ch, (void)dst, (void)first, (void)n, -1; }
bool dlog_app_on(void) { return false; }
int deep_read(int ch, int8_t *dst, unsigned n) { return (void)ch, (void)dst, (void)n, -1; }
const struct deep_info *deep_stats(void) { static const struct deep_info d; return &d; }
bool deep_hold(void) { return false; }
void deep_resume(bool restart) { (void)restart; }
bool usb_tx_busy(void) { return false; }
void uart_link_poll(void) {}

// A value of settings_text, KEY ending in '='
static const char *text_value(const char *key) {
    static uint8_t text[4096];
    static char v[32];
    struct tw w;
    memset(text, 0, sizeof text);
    tw_init(&w, text, 0, sizeof text - 1);
    settings_text(&w);
    const char *p = strstr((const char *)text, key);
    size_t n = 0;
    for (p = p ? p + strlen(key) : ""; p[n] && p[n] != '\n' && n + 1 < sizeof v; n++) v[n] = p[n];
    v[n] = 0;
    return v;
}

static const char *mode_text(void) { return text_value("acquire_mode="); }

// The newest record in the ring, its Acquire byte and its trigger block
static struct settings stored_rec(void) {
    struct settings s;
    uint16_t len;
    memset(&s, 0, sizeof s);
    CHECK(slog_read_any(&ring_fl, SETTINGS_VERSION, &s, sizeof s, &len) && len == sizeof s);
    return s;
}
static uint8_t stored_acq(void) {
    struct settings s = stored_rec();
    return settings_acq(&s);
}
static struct settings_trig stored_trig(void) { return stored_rec().trig; }

// Self calibration's trims of the newest record in the ring: found under stock's gateware, and under ours
static void stored_trims(struct ilv_cal *stock, struct ilv_cal *ours) {
    struct settings s;
    uint16_t len;
    memset(&s, 0, sizeof s);
    CHECK(slog_read_any(&ring_fl, SETTINGS_VERSION, &s, sizeof s, &len) && len == sizeof s);
    *stock = s.ilv;
    CHECK(settings_own_trims(&s, ours));
}

// A save: SETTINGS_SAVE_MS without a change, quiet
static void settle(void) {
    for (int k = 0; k < 20; k++) {
        now += 500;
        settings_poll(now, true);
    }
}

// A record as our gateware leaves it: the core, Hi-res and 32K
static void base_record(struct settings *s) {
    memset(s, 0, sizeof *s);
    s->timebase = 16, s->ch1_range = 6, s->ch2_range = 3, s->trig_source = 1, s->meas_ch = 1, s->brightness = 5;
    s->gen_duty = 50, s->gen_symmetry = 50, s->gen_freq_hz = 1000, s->gen_amp_mv = 1000, s->dec_source = 1;
    s->trend_span = METER_SPAN_DEFAULT;
    settings_set_acq(s, 3 | SETTINGS_A_HRES);
    s->persist = 1;
    s->avg = 5;  // 32 averages, not the mode
    s->segs = 7;  // 200 segments
    // Trims of both gatewares on this unit, different on purpose
    struct ilv_cal ours = {0};
    uint32_t tag = scope_unit_tag();
    for (int i = 0; i < 3; i++) s->ilv.unit[i] = ours.unit[i] = (uint8_t)(tag >> 8 * i);
    s->ilv.r[6] = (struct ilv_trim){.d5a = 13, .zero = {40, -60}};
    ours.r[6] = (struct ilv_trim){.d5a = -5, .zero = {-7, 9}};
    settings_set_own_trims(s, &ours);
}

// The running gateware's trims applied, changed, stored; the other's never applied and stored as they were, over a
// save and Restore defaults
static void trims_kept_apart(const struct settings *was) {
    bool own = scope_own_trims();
    struct ilv_cal stock, ours, set = *scope_ilv();
    CHECK(scope_ilv()->r[6].d5a == (own ? -5 : 13) && scope_ilv()->r[6].zero[1] == (own ? 9 : -60));
    set.r[6].d5a = 2;
    CHECK(scope_set_ilv(&set));
    settle();
    stored_trims(&stock, &ours);
    printf("trims stored: stock's %d, ours %d\n", stock.r[6].d5a, ours.r[6].d5a);
    CHECK((own ? ours : stock).r[6].d5a == 2);
    struct ilv_cal other;
    settings_own_trims(was, &other);
    if (own) CHECK(memcmp(&stock, &was->ilv, sizeof stock) == 0);
    else CHECK(memcmp(&ours, &other, sizeof ours) == 0);
    settings_defaults();
    struct ilv_cal stock2, ours2;
    stored_trims(&stock2, &ours2);
    CHECK(memcmp(&stock, &stock2, sizeof stock) == 0 && memcmp(&ours, &ours2, sizeof ours) == 0);
    CHECK(scope_ilv()->r[6].d5a == 2);
}

// The blocks after the trims: set through their modules, stored, loaded; a 232-byte record of the build before gives the
// defaults, which are stored as zeros but for one
static void later_blocks(struct settings s) {
    static const struct settings zero = {.timed.thin = 1};  // but Thin trace, on since 0.26.0
    const size_t at = offsetof(struct settings, loop_low), n = sizeof s - at;
    loop_cfg = (struct meterloop){-400, 1250, 3, METERLOOP_F_NAMUR};
    shape_now = GEN_TRI, decode_set_radix(DECODE_ASCII);  // stored as the ramp for older builds, with the switch
    settle();
    struct settings got = stored_rec();
    CHECK(got.loop_low == -400 && got.loop_high == 250 && got.loop_unit == 3 && got.loop_flags == METERLOOP_F_NAMUR);
    CHECK(strcmp(text_value("meter_loop_high_tenths="), "1250") == 0);
    CHECK(got.gen_shape == GEN_RAMP && got.gen_tri == 1 && got.dec_ascii == 1);
    CHECK(strcmp(text_value("generator_shape="), "triangle") == 0 && strcmp(text_value("decode_show_as="), "ascii") == 0);
    shape_now = GEN_SINE, decode_set_radix(DECODE_HEX);
    loop_cfg = (struct meterloop)METERLOOP_DEFAULT;  // a power-on: the module's boot state, then the record
    settings_init(MODE_SCOPE);
    CHECK(loop_cfg.low == -400 && loop_cfg.high == 1250 && loop_cfg.unit == 3 && loop_cfg.flags == METERLOOP_F_NAMUR);
    CHECK(shape_now == GEN_TRI && decode_radix() == DECODE_ASCII);
    settings_defaults();
    got = stored_rec();
    CHECK(loop_cfg.low == 0 && loop_cfg.high == 1000 && memcmp((char *)&got + at, (const char *)&zero + at, n) == 0);
    CHECK(shape_now == GEN_SINE && decode_radix() == DECODE_HEX);
    // The timed pulse: the pulse for older builds, its times in their units
    shape_now = GEN_TIMED, times[true] = (struct gentime){1000, GENTIME_S}, times[false] = (struct gentime){29000, GENTIME_S};
    settle();
    got = stored_rec();
    CHECK(got.gen_shape == GEN_PULSE && got.timed.on == 1);
    CHECK(strcmp(text_value("generator_shape="), "timed") == 0 && strcmp(text_value("generator_high="), "1.000s") == 0 &&
          strcmp(text_value("generator_low="), "29.000s") == 0);
    shape_now = GEN_SINE, times[true] = (struct gentime){1000, GENTIME_MS}, times[false] = (struct gentime){9000, GENTIME_MS};  // the boot state
    settings_init(MODE_SCOPE);
    CHECK(shape_now == GEN_TIMED && times[true].milli == 1000 && times[true].unit == GENTIME_S && times[false].milli == 29000 &&
          times[false].unit == GENTIME_S);
    settings_defaults();
    got = stored_rec();
    CHECK(shape_now == GEN_SINE && times[true].milli == 1000 && times[true].unit == GENTIME_MS && times[false].milli == 9000);
    CHECK(memcmp((char *)&got + at, (const char *)&zero + at, n) == 0);
    s.gen_shape = GEN_RAMP, s.gen_tri = 1, s.dec_ascii = 1;  // past the 232 bytes written: the ramp, hex
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, 232));
    loop_cfg = (struct meterloop)METERLOOP_DEFAULT;
    settings_init(MODE_SCOPE);
    CHECK(loop_cfg.low == 0 && loop_cfg.high == 1000 && shape_now == GEN_RAMP && decode_radix() == DECODE_HEX);
    scope_set_range_ch(1, 4);  // a change stores this build's length
    settle();
    got = stored_rec();
    CHECK(got.ch1_range == 4 && memcmp(&got.own, &s.own, sizeof s.own) == 0 && memcmp((char *)&got + at, (const char *)&zero + at, n) == 0);
}

// The block past 256: stored in full, loaded, and restored to its defaults; the clamp itself is off at every power-on.
// A 256-byte record (0.20.0 to 0.21.1) gives its defaults and is written back at this build's length
static void ext_block(void) {
    static const struct settings_ext zero;
    struct settings s;
    settle();
    s = stored_rec();
    CHECK(memcmp(&s.ext, &zero, sizeof zero) == 0);  // the defaults are zeros
    clamp_factor = 6670, clamp_on = true;
    alarm_cfg = (struct meteralarm){99999999, -12345678, METERALARM_OUTSIDE, 5};  // every digit counts
    settle();
    s = stored_rec();
    CHECK(s.ext.clamp_factor == 6670 && settings_ext_valid(&s.ext));
    CHECK(strcmp(text_value("meter_clamp_uv_per_a="), "66700") == 0);
    CHECK(strcmp(text_value("meter_alarm="), "outside") == 0 && strcmp(text_value("meter_alarm_unit="), "kOhm") == 0);
    CHECK(strcmp(text_value("meter_alarm_high_thousandths="), "99999999") == 0 &&
          strcmp(text_value("meter_alarm_low_thousandths="), "-12345678") == 0);
    alarm_cfg = (struct meteralarm){0};
    clamp_factor = METERCLAMP_DEFAULT;  // a power-on: the module's boot state, then the record
    settings_init(MODE_SCOPE);
    CHECK(clamp_factor == 6670 && !clamp_on);
    CHECK(alarm_cfg.high == 99999999 && alarm_cfg.low == -12345678 && alarm_cfg.mode == METERALARM_OUTSIDE && alarm_cfg.unit == 5);
    clamp_on = true;
    settings_defaults();
    s = stored_rec();
    CHECK(clamp_factor == METERCLAMP_DEFAULT && !clamp_on && memcmp(&s.ext, &zero, sizeof zero) == 0);
    CHECK(alarm_cfg.mode == METERALARM_OFF && alarm_cfg.high == 0 && alarm_cfg.low == 0 && alarm_cfg.unit == 0);
    alarm_cfg = (struct meteralarm){5000, 0, METERALARM_ABOVE, 0};
    clamp_factor = 6670;
    settle();
    s = stored_rec();
    CHECK(s.ext.clamp_factor == 6670);
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, SETTINGS_V1K_LEN));  // an older build saved in between
    clamp_factor = METERCLAMP_DEFAULT;
    alarm_cfg = (struct meteralarm){0};
    settings_init(MODE_SCOPE);
    CHECK(clamp_factor == METERCLAMP_DEFAULT && alarm_cfg.mode == METERALARM_OFF && alarm_cfg.high == 0);
}

// Dim after 10 and 30 min over a power-off, an older build's save and Restore defaults
static void dim_kept(void) {
    static const char *const shown[] = {"0", "1", "2", "3", "4", "5"};
    for (int c = 5; c >= 0; c--) {
        dim_now = c;
        settle();
        struct settings s = stored_rec();
        CHECK(s.dim == (c < 3 ? c : 3) && s.ext.dim_more == (c > 3 ? c - 3 : 0));  // what 0.20.0 to 0.21.1 accept
        CHECK(strcmp(text_value("dim_choice="), shown[c]) == 0);
        dim_now = 0;
        settings_init(MODE_SCOPE);
        CHECK(dim_now == c);
    }
    dim_now = 5;
    settle();
    struct settings s = stored_rec();
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, SETTINGS_V1K_LEN));  // an older build saved something else: 5 min
    dim_now = 0;  // the boot state
    settings_init(MODE_SCOPE);
    CHECK(dim_now == 3);
    dim_now = 5;
    settings_defaults();
    CHECK(dim_now == 0 && stored_rec().dim == 0 && stored_rec().ext.dim_more == 0);
}

// Restore defaults gives RS-485's and CAN's input and the baud and CAN's bit rate their power-on values, whichever
// protocol was chosen: the record holds the chosen one's only, and its default (Off) reaches just the first of each
static void decode_restored(void) {
    static const enum decode_proto chosen[] = {DECODE_CAN, DECODE_RS485, DECODE_UART, DECODE_OFF};
    decode_set_proto(DECODE_CAN);
    const bool can_rx = decode_rx();  // the power-on values: nothing has set these yet
    const uint32_t can_rate = decode_baud();
    decode_set_proto(DECODE_RS485);
    const bool rs485_rx = decode_rx();
    const uint32_t baud = decode_baud();
    CHECK(can_rx && !rs485_rx && can_rate == 0 && baud == 0);
    for (unsigned i = 0; i < sizeof chosen / sizeof chosen[0]; i++) {
        decode_set_proto(DECODE_CAN), decode_set_rx(!can_rx), decode_set_baud(250000);
        decode_set_proto(DECODE_RS485), decode_set_rx(!rs485_rx), decode_set_baud(9600);
        decode_set_proto(chosen[i]);
        settings_defaults();
        CHECK(decode_proto() == DECODE_OFF);
        struct settings r = stored_rec();  // stored as ever: the core's own defaults
        CHECK(settings_dec_proto(&r) == DECODE_OFF && !settings_dec_rx(&r) && r.dec_baud == 0);
        decode_set_proto(DECODE_CAN);
        CHECK(decode_rx() == can_rx && decode_baud() == can_rate);
        decode_set_proto(DECODE_RS485);
        CHECK(decode_rx() == rs485_rx && decode_baud() == baud);
    }
    decode_set_proto(DECODE_OFF);
}

// Timebase > Fine and a fine timebase in the Trig point block's former spare bytes: applied under ours and stored as
// changed; under stock's the nearest step, Fine kept for ours
static void fine_timebase(struct settings s, bool ours) {
    unsigned t = timebase_of_ns(3470);
    s.timebase = 9, s.hoff = 12, s.vernier = 1, s.tb_fine[0] = (uint8_t)t, s.tb_fine[1] = (uint8_t)(t >> 8);
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
    settings_init(MODE_SCOPE);
    struct scope_info si;
    scope_info(&si);
    struct settings r;
    if (ours) {
        CHECK(scope_vernier() && si.timebase == t && scope_hoff_setting() == 12);
        CHECK(strcmp(text_value("timebase="), "3.47us") == 0 && strcmp(text_value("timebase_fine="), "on") == 0);
        CHECK(scope_set_timebase(timebase_of_ns(3500)));
        settle();
        r = stored_rec();
        CHECK(r.timebase == 9 && r.vernier == 1 && (r.tb_fine[0] | r.tb_fine[1] << 8) == (int)timebase_of_ns(3500));
        CHECK(scope_set_vernier(false));  // the nearest step: no fine one left
        settle();
        r = stored_rec();
        CHECK(r.timebase == 9 && r.vernier == 0 && r.tb_fine[0] == 0 && r.tb_fine[1] == 0);
        return;
    }
    CHECK(!scope_vernier() && !scope_set_vernier(true) && si.timebase == 9 && scope_hoff_setting() == 0);
    CHECK(strcmp(text_value("timebase="), "5.0us") == 0 && strcmp(text_value("timebase_fine="), "on") == 0);
    scope_set_range_ch(1, 5);  // a change stores
    settle();
    r = stored_rec();
    CHECK(r.timebase == 9 && r.vernier == 1 && r.tb_fine[0] == 0 && r.tb_fine[1] == 0);
}

// Display > Interpolation in the switches block's former spare byte: 1 Linear, anything else the default, Sinc; under
// ours applied and stored as changed, under stock's kept
static void interpolation(struct settings s, bool ours) {
    static const uint8_t held[] = {0, 1, 2, 0xFF};
    for (unsigned k = 0; k < sizeof held; k++) {
        s.interp = held[k];
        bool lines = held[k] == 1;
        CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
        settings_init(MODE_SCOPE);
        CHECK(scope_can_sinc() == ours && scope_sinc() == !(ours && lines));
        CHECK(strcmp(text_value("interpolation="), lines ? "linear" : "sinc") == 0);
        scope_set_range_ch(1, k % 2 ? 5 : 6);  // a change stores
        settle();
        CHECK(stored_rec().ch1_range == (k % 2 ? 5 : 6) && stored_rec().interp == lines);
    }
    CHECK(scope_set_sinc(false) == ours);
    settle();
    CHECK(stored_rec().interp == ours && scope_set_sinc(true) == ours);
    settle();
    CHECK(stored_rec().interp == 0);
}

// Display > Thin trace in the timed pulse's block, a spare byte: 1 on, anything else off, the default; the rest as Interpolation
static void thin_trace(struct settings s, bool ours) {
    static const uint8_t held[] = {0, 1, 2, 0xFF};
    for (unsigned k = 0; k < sizeof held; k++) {
        s.timed.thin = held[k];
        bool on = held[k] == 1;
        CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
        settings_init(MODE_SCOPE);
        CHECK(scope_can_thin() == ours && scope_thin() == (ours && on));
        CHECK(strcmp(text_value("thin_trace="), on ? "on" : "off") == 0);
        scope_set_range_ch(1, k % 2 ? 5 : 6);  // a change stores
        settle();
        CHECK(stored_rec().ch1_range == (k % 2 ? 5 : 6) && stored_rec().timed.thin == on);
    }
    CHECK(scope_set_thin(true) == ours);
    settle();
    CHECK(stored_rec().timed.thin == ours && scope_set_thin(false) == ours);
    settle();
    CHECK(stored_rec().timed.thin == 0);
    settings_defaults();  // on by default since 0.26.0, and stored so under stock's gateware too
    CHECK(scope_thin() == ours && stored_rec().timed.thin == 1);
    scope_set_thin(false);
    settle();
}


// Both traces' positions over a restart, and with them levels past 4 divisions from 0 V, to the count at a step and at a
// fine V/div, while an older build's fields hold 4 divisions; without them the trace is centred
static void positions(bool ours) {
    struct settings old = stored_rec();  // as 0.22.0 writes it, nothing in the positions' bytes: the power-on ones
    memset(old.ext.pos, 0, sizeof old.ext.pos);
    settings_ext_seal(&old.ext);
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &old, sizeof old));
    scope_set_pos(1, 9), scope_set_pos(2, 9);
    settings_init(MODE_SCOPE);
    struct scope_channel c, c2;
    struct scope_trigger t;
    scope_channel(1, &c), scope_channel(2, &c2);
    CHECK(c.pos == 0 && c2.pos == -50);
    scope_set_source(1), scope_set_coupling(SCOPE_TC_DC);  // an AC level doesn't move with the position
    CHECK(scope_set_trig_kind(SCOPE_TK_RUNT) == ours);
    for (int k = 0; k < (ours ? 4 : 2); k++) {
        int dir = k & 1 ? -1 : 1;
        scope_set_range_ch(1, 5);
        if (k >= 2) CHECK(scope_set_vdiv_vernier(1, true) && scope_set_vdiv_uv(1, 470000));
        CHECK(scope_set_pos(1, -100 * dir) && scope_set_pos(2, 37 * dir));
        scope_channel(1, &c);
        int64_t div = (int64_t)c.uv * c.probe;
        scope_set_trigger_uv(dir * 6 * div);
        if (ours) scope_set_trigger2_uv(dir * 7 * div);
        scope_trigger(&t);
        int64_t l1 = t.level_uv, l2 = t.level2_uv;
        CHECK(llabs(l1) > 5 * div && (!ours || llabs(l2) > 6 * div));
        settle();
        struct settings r = stored_rec();
        CHECK(settings_level_valid(r.trig_mv) && settings_trig_valid(&r.trig) && settings_ext_valid(&r.ext) && r.ext.level);
        CHECK(settings_level_unpack(r.trig_mv, (long)scope_range_mv(r.ch1_range) * c.probe) ==
              dir * 4LL * scope_range_mv(r.ch1_range) * 1000 * c.probe);
        scope_set_trigger_uv(0), scope_set_trigger2_uv(0);
        scope_set_pos(1, 0), scope_set_pos(2, 0);  // as at power-on
        settings_init(MODE_SCOPE);
        scope_channel(1, &c), scope_channel(2, &c2), scope_trigger(&t);
        CHECK(c.pos == -100 * dir && c2.pos == 37 * dir && t.level_uv == l1 && t.level2_uv == l2);
        CHECK(atoi(text_value("ch1_position_counts=")) == c.pos && atoi(text_value("ch2_position_counts=")) == c2.pos);
    }
    if (ours) scope_set_vdiv_vernier(1, false);
    scope_set_trigger_uv(0), scope_set_trigger2_uv(0);
    scope_set_pos(1, 0), scope_set_pos(2, -50);
    scope_set_trig_kind(SCOPE_TK_EDGE);
    settle();
    struct settings r = stored_rec();
    CHECK(!r.ext.level && !r.ext.level2 && !r.ext.pos[0] && !r.ext.pos[1]);
    settings_init(MODE_SCOPE);  // its defaults are the state it finds: the positions' as at power-on
    CHECK(scope_set_pos(1, 90) && scope_set_pos(2, 30));
    scope_stop_now();
    settings_defaults();  // stopped as well, as from the meter's screen
    scope_channel(1, &c), scope_channel(2, &c2);
    CHECK(c.pos == 0 && c2.pos == -50 && settings_pos(&(struct settings){0}, 2) == -50);
    r = stored_rec();
    CHECK(!r.ext.pos[0] && !r.ext.pos[1]);
    scope_run(true);
    for (int n = -100; n <= 100; n++) {
        settings_set_pos(&r, 1, n), settings_set_pos(&r, 2, -n);
        CHECK(settings_pos(&r, 1) == n && settings_pos(&r, 2) == -n);
    }
    settings_set_pos(&r, 1, 101), settings_set_pos(&r, 2, -128);  // off the screen: the defaults
    CHECK(settings_pos(&r, 1) == 0 && settings_pos(&r, 2) == -50);
    uint8_t text[VFAT_SETTINGS_SIZE + 1];
    struct tw w;
    tw_init(&w, text, 0, sizeof text);
    settings_text(&w);
    printf("SETTINGS.TXT: %u bytes\n", (unsigned)w.pos);
    CHECK(w.pos < VFAT_SETTINGS_SIZE - 200U);  // SETTINGS.TXT holds it whole, longer values too
}

// Channel > Fine and a fine V/div in Acquire's former spare bytes, the levels in the trigger block's: under ours applied
// and stored as changed, the level to the count also where the nearest step's 4 divisions don't reach; an older build
// reads the nearest step and the same volts; under stock's that step, Fine kept for ours
static void fine_vdiv(struct settings s, bool ours) {
    struct scope_channel c, c2;
    struct scope_trigger t;
    struct settings r;
    memset(&s.trig, 0, sizeof s.trig);
    s.vernier = 0, s.trig_source = 1, s.trig_ac = 0;
    s.ch1_range = 7, s.ch2_range = 2;  // 2.95 V: measured at 5 V, nearest 2 V; CH2 at a step with Fine on
    s.trig_mv = SL_ZERO + 40;          // of the 2 V step: 3.2 V
    s.trig.range_level = 16;           // the same of the 5 V range
    settings_trig_seal(&s.trig);
    settings_set_vdiv(&s, 1, vdiv_code(true, 2950000));
    settings_set_vdiv(&s, 2, vdiv_code(true, 50000));
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
    settings_init(MODE_SCOPE);
    scope_channel(1, &c), scope_channel(2, &c2), scope_trigger(&t);
    if (!ours) {
        CHECK(c.uv == 2000000 && c.range == 7 && c2.uv == 50000 && !scope_vdiv_vernier(1) && !scope_set_vdiv_vernier(1, true));
        CHECK(t.level_uv == 3200000LL * c.probe && strcmp(text_value("ch1_vdiv="), "2V") == 0);
        scope_set_range_ch(1, 5);  // a change stores
        settle();
        r = stored_rec();
        CHECK(r.ch1_range == 5 && settings_vdiv(&r, 1) == VDIV_CODE_STEP && settings_vdiv(&r, 2) == VDIV_CODE_STEP);
        return;
    }
    CHECK(c.uv == 2950000 && c.range == 8 && c2.uv == 50000 && scope_vdiv_vernier(1) && scope_vdiv_vernier(2));
    CHECK(t.level_uv == 3200000LL * c.probe && strcmp(text_value("ch1_vdiv="), "2.95V") == 0 &&
          strcmp(text_value("ch1_vdiv_fine="), "on") == 0 && strcmp(text_value("ch2_vdiv="), "50mV") == 0);
    // Every count of the range on the screen, both levels, over a restart; the core's count is the step's nearest
    static const uint32_t uvs[] = {2950000, 3150000, 3170000, 1010000, 11000};
    CHECK(scope_set_trig_kind(SCOPE_TK_RUNT));
    for (unsigned i = 0; i < sizeof uvs / sizeof uvs[0]; i++) {
        CHECK(scope_set_vdiv_uv(1, uvs[i]));
        unsigned step = vdiv_nearest(uvs[i]);
        for (int n = 100; n > -100; n -= 33) {
            scope_channel(1, &c);
            int64_t count = (int64_t)scope_range_mv(c.range) * c.probe * 40;
            scope_set_trigger_uv(n * count), scope_set_trigger2_uv(-n * count);
            scope_trigger(&t);
            int64_t l1 = t.level_uv, l2 = t.level2_uv;
            CHECK(l1 % count == 0 && llabs(l1) <= 4LL * uvs[i] * c.probe && llabs(l1) > 4LL * uvs[i] * c.probe * abs(n) / 100 - 2 * count);
            settle();
            r = stored_rec();
            int64_t old = settings_level_unpack(r.trig_mv, (long)scope_range_mv((int)step) * c.probe), err = llabs(old - l1);
            bool reached = llabs(l1) <= 4LL * scope_range_mv((int)step) * 1000 * c.probe;
            CHECK(r.ch1_range == step && settings_level_valid(r.trig_mv) && settings_trig_valid(&r.trig) &&
                  (!reached || err <= (int64_t)scope_range_mv((int)step) * c.probe * 20 + 1));
            CHECK(scope_set_range_ch(1, 0) && (scope_set_trigger_uv(0), scope_set_trigger2_uv(0)));
            settings_init(MODE_SCOPE);
            scope_channel(1, &c), scope_trigger(&t);
            CHECK(c.uv == uvs[i] && t.level_uv == l1 && t.level2_uv == l2);
        }
    }
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_vdiv_vernier(1, false) && scope_set_vdiv_vernier(2, false));
    scope_set_trigger_uv(0), scope_set_trigger2_uv(0);
    settle();
    r = stored_rec();
    static const uint8_t none[3];
    CHECK(r.ch1_range == 0 && memcmp(r.vdiv, none, 3) == 0 && r.trig.range_level == 0 && r.trig.range_level2 == 0);
    s.ch1_range = 5;  // an older build's change of the step alone: the value beside it no longer counts
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
    settings_init(MODE_SCOPE);
    scope_channel(1, &c);
    CHECK(c.uv == 500000 && scope_vdiv_vernier(1));
}

#ifdef GW_HARNESS
static uint32_t reg32(uint8_t lo) { return fpga_read(lo) | (uint32_t)fpga_read((uint8_t)(lo + 1)) << 16; }

// The UART trigger: stored in its own block with Edge in the trigger's, applied with its level as DC's and the coupling
// and edge kept beside it; under an image without it left stored, Edge meanwhile, and given up when another kind is picked
static void uart_trigger(struct settings s) {
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
    settings_init(MODE_SCOPE);
    CHECK(scope_can_serial() && scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_edge(SCOPE_EDGE_EITHER) && scope_set_coupling(SCOPE_TC_AC));
    struct scope_trigger t;
    scope_set_trigger_uv(100000);
    const struct scope_serial want = {SCOPE_SE_PARITY, SCOPE_SQ_LESS, 0xA5, true, 17, 250000};
    struct scope_serial got;
    const struct scope_serial_line line = {115200, 8, 2, false};
    scope_set_serial_line(&line);
    CHECK(scope_set_serial(&want) && scope_set_trig_kind(SCOPE_TK_SERIAL));
    scope_set_trigger_uv(1640000);
    scope_trigger(&t);
    int64_t level = t.level_uv;
    settle();
    struct settings r = stored_rec();
    CHECK(!r.trig_ac && r.ser.ac == 1);  // an older image or build: Edge, DC, at this level
    CHECK(!strcmp(text_value("trigger_coupling="), "ac"));
    CHECK(r.trig.kind == SCOPE_TK_EDGE && settings_trig_valid(&r.trig) && settings_serial(&r.ser, &got) && !memcmp(&got, &want, sizeof got));
    CHECK(!strcmp(text_value("trigger_type="), "uart") && !strcmp(text_value("trigger_uart_event="), "parity_error") &&
          !strcmp(text_value("trigger_uart_idle_us="), "250000"));
    const struct scope_serial other = {SCOPE_SE_DATA, 0, 0, false, 0, SCOPE_SER_IDLE_US};
    scope_set_trig_kind(SCOPE_TK_EDGE), scope_set_edge(SCOPE_EDGE_RISE), scope_set_coupling(SCOPE_TC_DC);
    scope_set_serial(&other);
    scope_set_trigger_uv(0);
    settings_init(MODE_SCOPE);
    scope_trigger(&t);
    scope_serial(&got);
    CHECK(t.kind == SCOPE_TK_SERIAL && !memcmp(&got, &want, sizeof got) && t.level_uv == level && !t.ac &&
          t.coupling == SCOPE_TC_AC && t.edge == SCOPE_EDGE_EITHER);
    CHECK(fpga_read(0x30) == 0x70 && reg32(0x35) == 250000 * 125 && fpga_read(0x3B) == 17 && fpga_read(0x3F) == 0x3C00);
    settle();
    struct settings again = stored_rec();
    CHECK(!memcmp(&again.ser, &r.ser, sizeof r.ser) && !memcmp(&again.trig, &r.trig, sizeof r.trig));
    // Our gateware lost (gwfault.c): what is set now is stored, not what the last boot loaded
    struct scope_serial late = want;
    late.value = 0x33, late.event = SCOPE_SE_DATA;
    CHECK(scope_set_serial(&late));
    scope_down();
    CHECK(!scope_can_serial());
    settle();
    again = stored_rec();
    CHECK(settings_serial(&again.ser, &got) && !memcmp(&got, &late, sizeof got) && again.ser.ac == 1);
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &r, sizeof r));
    // Edge chosen and saved, then our gateware lost: UART doesn't come back
    scope_init();
    settings_init(MODE_SCOPE);
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE));
    settle();
    scope_down();
    CHECK(!scope_can_serial() && scope_set_range_ch(1, 6));
    settle();
    again = stored_rec();
    CHECK(again.ch1_range == 6 && !settings_serial(&again.ser, &got));
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &r, sizeof r));
    // The FPGA loaded with an image without it
    features = 0x3FF;
    scope_init();
    settings_init(MODE_SCOPE);
    scope_trigger(&t);
    CHECK(!scope_can_serial() && t.kind == SCOPE_TK_EDGE && !scope_set_serial(&other));
    CHECK(t.coupling == SCOPE_TC_DC && !t.ac && t.level_uv == level);
    scope_set_range_ch(1, 5);
    settle();
    again = stored_rec();
    CHECK(again.ch1_range == 5 && !memcmp(&again.ser, &r.ser, sizeof r.ser) && again.trig.kind == SCOPE_TK_EDGE);
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE));
    settle();
    again = stored_rec();
    CHECK(again.trig.kind == SCOPE_TK_PULSE && !settings_serial(&again.ser, &got) && !memcmp(&got, &want, sizeof got));
    features = 0xFFFF;
    scope_init();
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_serial(&other));  // settings_init takes this as the defaults
    settings_init(MODE_SCOPE);
    scope_trigger(&t);
    CHECK(scope_can_serial() && t.kind == SCOPE_TK_PULSE);
    scope_set_trig_kind(SCOPE_TK_SERIAL);  // Restore defaults leaves it
    settings_defaults();
    scope_trigger(&t);
    scope_serial(&got);
    CHECK(t.kind == SCOPE_TK_EDGE && !memcmp(&got, &other, sizeof got));
}

#ifdef GW_HARNESS
// The I2C trigger, as the UART one: its own block, Edge in the trigger's, each line's level its own channel's
static void i2c_trigger(struct settings s) {
    static const struct scope_i2c none;
    const struct scope_i2c want = {.event = SCOPE_IE_DATA, .dir = 1, .ack = 2, .qual = SCOPE_SQ_GREATER, .addr = 0x50, .addr_mask = 0x7F,
                                   .value = 0x34, .mask = 0xF0, .value2 = 0x56, .mask2 = 0xFF, .nth = 300};
    struct scope_i2c got;
    struct scope_trigger t;
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
    settings_init(MODE_SCOPE);
    CHECK(scope_can_i2c() && scope_set_display(2, true) && scope_set_trig_kind(SCOPE_TK_EDGE));
    CHECK(scope_set_source(1) && scope_set_edge(SCOPE_EDGE_FALL) && scope_set_coupling(SCOPE_TC_LFREJ));
    decode_set_sda(2);
    scope_set_i2c_sda(2);
    CHECK(scope_set_i2c(&want) && scope_set_trig_kind(SCOPE_TK_I2C));
    scope_level_dc_restore(1, 11 * (int32_t)scope_range_mv(6) * 40);
    scope_level_dc_restore(2, -23 * (int32_t)scope_range_mv(3) * 40);
    int16_t scl = (int16_t)fpga_read(0x33), sda = (int16_t)fpga_read(0x31);
    CHECK(fpga_read(0x30) == 0x74 && scl == 11 && sda == -23 - 50);  // CH2 is at -2 div
    settle();
    struct settings r = stored_rec(), again;
    // What 0.25.0 reads: Edge, CH1's falling one, DC, at the level SCL has, and no UART trigger
    CHECK(r.trig.kind == SCOPE_TK_EDGE && settings_trig_valid(&r.trig) && r.trig_source == 1 && r.trig_falling && !r.trig_ac);
    struct scope_serial ser;
    CHECK(!settings_serial(&r.ser, &ser) && !r.ser.on && settings_level_valid(r.trig_mv) && r.i2c.ac == 1 && r.i2c.other == -23);
    CHECK(settings_i2c(&r.i2c, &got) && !memcmp(&got, &want, sizeof got) && r.i2c.sda == 1);
    CHECK(!strcmp(text_value("trigger_type="), "i2c") && !strcmp(text_value("trigger_i2c_event="), "data") &&
          !strcmp(text_value("trigger_i2c_byte="), "300") && !strcmp(text_value("trigger_i2c_sda_channel="), "2") &&
          !strcmp(text_value("trigger_i2c_acknowledge="), "no_ack") && !strcmp(text_value("trigger_i2c_value_mask="), "240"));
    // Applied over other settings: the registers as they were
    uint32_t words[5];
    for (uint8_t i = 0; i < 5; i++) words[i] = reg32((uint8_t)(0x37 + 2 * i));
    scope_set_trig_kind(SCOPE_TK_EDGE), scope_set_i2c(&none), decode_set_sda(1), scope_set_i2c_sda(1), scope_set_coupling(SCOPE_TC_DC);
    scope_level_dc_restore(1, 0), scope_level_dc_restore(2, 0);
    CHECK(fpga_read(0x30) != 0x74);
    settings_init(MODE_SCOPE);
    scope_trigger(&t), scope_i2c(&got);
    CHECK(t.kind == SCOPE_TK_I2C && !memcmp(&got, &want, sizeof got) && scope_i2c_sda() == 2 && decode_sda() == 2 &&
          t.edge == SCOPE_EDGE_FALL);
    CHECK(fpga_read(0x30) == 0x74 && (int16_t)fpga_read(0x33) == scl && (int16_t)fpga_read(0x31) == sda);
    for (uint8_t i = 0; i < 5; i++) CHECK(words[i] == reg32((uint8_t)(0x37 + 2 * i)));
    settle();
    again = stored_rec();
    CHECK(!memcmp(&again.i2c, &r.i2c, sizeof r.i2c) && !memcmp(&again.trig, &r.trig, sizeof r.trig) && again.trig_mv == r.trig_mv);
    // The record as 0.25.0 leaves it, without the block: Edge, and everything before the block as it was
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &r, SETTINGS_V1M_LEN));
    scope_set_i2c(&none), scope_set_trig_kind(SCOPE_TK_EDGE);  // as at power-on
    settings_init(MODE_SCOPE);
    scope_trigger(&t), scope_i2c(&got);
    CHECK(t.kind == SCOPE_TK_EDGE && !memcmp(&got, &none, sizeof got));
    settle();
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &r, sizeof r));
    // One channel off while it is the type: kept, stored and back
    settings_init(MODE_SCOPE);
    CHECK(scope_set_display(2, false));
    settle();
    again = stored_rec();
    CHECK(settings_i2c(&again.i2c, &got));
    settings_init(MODE_SCOPE);
    scope_trigger(&t);
    CHECK(t.kind == SCOPE_TK_I2C && !scope_i2c_both() && (fpga_read(0x30) & 0x70) == 0 && scope_set_display(2, true) && fpga_read(0x30) == 0x74);
    // An image with UART's alone: Edge meanwhile, the block kept while it is Edge, given up with another kind
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &r, sizeof r));
    features = 0xDFFF;
    scope_init();
    settings_init(MODE_SCOPE);
    scope_trigger(&t);
    CHECK(!scope_can_i2c() && scope_can_serial() && t.kind == SCOPE_TK_EDGE && (fpga_read(0x30) & 0x70) == 0);
    scope_set_range_ch(1, 5);
    settle();
    again = stored_rec();
    CHECK(again.ch1_range == 5 && !memcmp(&again.i2c, &r.i2c, sizeof r.i2c));
    CHECK(scope_set_trig_kind(SCOPE_TK_SERIAL));
    settle();
    again = stored_rec();
    CHECK(settings_serial(&again.ser, &ser) && !settings_i2c(&again.i2c, &got) && !memcmp(&got, &want, sizeof got) && again.i2c.sda == 1);
    features = 0xFFFF;
    scope_init();
    settings_init(MODE_SCOPE);
    scope_trigger(&t);
    CHECK(scope_can_i2c() && t.kind == SCOPE_TK_SERIAL);
    // Restore defaults leaves it
    CHECK(scope_set_display(2, true) && scope_set_i2c(&none) && scope_set_trig_kind(SCOPE_TK_EDGE));
    decode_set_sda(1);
    settings_init(MODE_SCOPE);  // the defaults are the state it finds
    scope_set_i2c(&want), scope_set_trig_kind(SCOPE_TK_I2C);
    settings_defaults();
    scope_trigger(&t), scope_i2c(&got);
    CHECK(t.kind == SCOPE_TK_EDGE && !memcmp(&got, &none, sizeof got) && decode_sda() == 1);
}
#endif

// Under our gateware: a stored Runt applied into the trigger's registers and collected back byte for byte; then each
// field changed through the setters and stored, and the defaults stored as zeros
int main(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}  // fpga_wait_ready
    scope_init();
    CHECK(scope_can_trig_kinds());
    memset(ring, 0xFF, sizeof ring);
    struct settings s;
    base_record(&s);
    s.trig = (struct settings_trig){.kind = SCOPE_TK_RUNT, .when = SCOPE_WHEN_INSIDE, .nth = 3, .low_ns = 400,
                                    .up_ns = 9000, .hold_ns = 1000000, .level2 = -12};
    s.trig_ac = 1;
    s.trig_mv = SL_ZERO + 12;  // LF reject's level is AC's
    settings_trig_set_more(&s.trig, SETTINGS_T_ALL);
    settings_trig_seal(&s.trig);
    const struct settings_trig trig_was = s.trig;
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
    now = 1000;
    settings_init(MODE_SCOPE);
    struct scope_trigger t;
    scope_trigger(&t);
    CHECK(t.nrej && strcmp(text_value("trigger_noise_reject="), "on") == 0);
    CHECK(t.coupling == SCOPE_TC_LFREJ && fpga_read(0x30) >> 8 == 9 && (int8_t)fpga_read(0x31) == 12 &&
          strcmp(text_value("trigger_coupling="), "lf_reject") == 0);
    CHECK(t.edge == SCOPE_EDGE_EITHER && (fpga_read(0x30) & 3) == 2 && strcmp(text_value("trigger_edge="), "either") == 0);
    CHECK(t.kind == SCOPE_TK_RUNT && t.when == SCOPE_WHEN_INSIDE && t.nth == 3 && t.low_ns == 400 &&
          t.up_ns == 9000 && t.hold_ns == 1000000);
    struct scope_channel c;
    scope_channel(1, &c);
    int64_t count_uv = (int64_t)scope_range_mv(c.range) * c.probe * 1000 / 25;  // a count at the probe tip
    CHECK(t.level2_uv == -12 * count_uv);
    printf("applied: TRG_MODE %04X, HOLD %lu, COUNT %u, LEVEL2 %d, level 2 %lld uV\n", fpga_read(0x30),
           (unsigned long)reg32(0x39), fpga_read(0x3B), (int8_t)fpga_read(0x33), (long long)t.level2_uv);
    CHECK((fpga_read(0x30) >> 4 & 7) == 2 && reg32(0x39) == 125000 && fpga_read(0x3B) == 3);
    CHECK(strcmp(text_value("trigger_type="), "runt") == 0);
    settle();
    struct settings_trig got = stored_trig();
    CHECK(memcmp(&got, &trig_was, sizeof got) == 0);  // nothing changed: collected as applied
    CHECK(scope_acq() == SCOPE_ACQ_HRES && strcmp(mode_text(), "high_resolution") == 0);
    CHECK(stored_acq() == (3 | SETTINGS_A_HRES));  // ours takes the Acquire block too
    CHECK(scope_persist() && stored_rec().persist == 1 && strcmp(text_value("persistence="), "infinite") == 0);
    CHECK(fpga_read(0xDC) & 1);
    CHECK(scope_set_persist(false));
    settle();
    CHECK(stored_rec().persist == 0 && !(fpga_read(0xDC) & 1) && strcmp(text_value("persistence="), "off") == 0);
    CHECK(scope_averages() == 5 && stored_rec().avg == 5 && strcmp(text_value("averages="), "32") == 0);
    CHECK(scope_set_acq(SCOPE_ACQ_AVG) && scope_set_averages(1) && !scope_set_averages(0) && !scope_set_averages(6));
    settle();
    CHECK(stored_rec().avg == (SETTINGS_V_ON | 1) && stored_acq() == 3 && strcmp(mode_text(), "average") == 0);
    CHECK(fpga_read(0x11) & 0x200 && fpga_read(0x28) == 1);
    settings_init(MODE_SCOPE);
    CHECK(scope_acq() == SCOPE_ACQ_AVG && scope_averages() == 1);
    CHECK(scope_set_averages(SCOPE_AVG_LOG2) && scope_set_acq(SCOPE_ACQ_SAMPLE));
    settle();
    CHECK(stored_rec().avg == 0 && !(fpga_read(0x11) & 0x200));  // the default is a zero
    CHECK(scope_segments_value(scope_segments()) == 200 && !scope_segments_on() && stored_rec().segs == 7);
    CHECK(strcmp(text_value("segments="), "200") == 0 && scope_set_segments_n(0) && scope_set_segments(true));
    settle();
    CHECK(stored_rec().segs == 1);
    settings_init(MODE_SCOPE);  // the number kept, the mode not
    CHECK(scope_segments() == 0 && !scope_segments_on() && scope_set_segments_n(SCOPE_SEGS_DEFAULT));
    settle();
    CHECK(stored_rec().segs == 0);
    // Each field through its setter, stored (the limits as set, swapped ones too)
    CHECK(scope_set_trig_kind(SCOPE_TK_SLOPE) && scope_set_trig_when(SCOPE_WHEN_OUTSIDE));
    CHECK(scope_set_trig_time(false, 2500) && scope_set_trig_time(true, 700) && scope_set_holdoff(0) &&
          scope_set_nth(7) && scope_set_trigger2_uv(20 * count_uv));
    settle();
    got = stored_trig();
    printf("stored: kind %u when %u low %lu up %lu hold %lu nth %u level2 %d\n", got.kind, got.when,
           (unsigned long)got.low_ns, (unsigned long)got.up_ns, (unsigned long)got.hold_ns, got.nth, got.level2);
    CHECK(settings_trig_valid(&got) && got.kind == SCOPE_TK_SLOPE && got.when == SCOPE_WHEN_OUTSIDE &&
          got.low_ns == 2500 && got.up_ns == 700 && got.hold_ns == 0 && got.nth == 7 && got.level2 == 20);
    CHECK(fpga_read(0x34) == 3 && reg32(0x35) == 88 && reg32(0x37) == 313);  // 700 ns, 2500 ns sorted
    // The defaults: a block of zeros
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_trig_when(SCOPE_WHEN_GREATER));
    CHECK(scope_set_trig_time(false, SCOPE_TRIG_LOW_NS) && scope_set_trig_time(true, SCOPE_TRIG_UP_NS) &&
          scope_set_nth(SCOPE_TRIG_NTH_DEFAULT) && scope_set_trigger2_uv(0) && scope_set_noise_reject(false) && scope_set_coupling(SCOPE_TC_DC));
    settle();
    got = stored_trig();
    static const struct settings_trig zero;
    CHECK(memcmp(&got, &zero, sizeof got) == 0);
    trims_kept_apart(&s);
    later_blocks(s);
    decode_restored();
    ext_block();
    dim_kept();
    interpolation(s, true);
    thin_trace(s, true);
    fine_timebase(s, true);
    positions(true);
    fine_vdiv(s, true);
    uart_trigger(s);
#ifdef GW_HARNESS
    i2c_trigger(s);
#endif
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
#else
// Persistence: kept as stored where the gateware has none (stock's), till Restore defaults
static void persist_kept(void) {
    CHECK(!scope_can_persist() && !scope_set_persist(true) && !scope_persist() && !scope_clear_display());
    CHECK(stored_rec().persist == 1);
    CHECK(!scope_can_segments() && !scope_set_segments(true) && stored_rec().segs == 7);  // the segments' number too
}

// Average stored as the mode: kept the same way, given up once another mode is picked; its number stays
static void average_kept(struct settings s) {
    CHECK(!scope_can_average() && !scope_set_acq(SCOPE_ACQ_AVG) && !scope_set_averages(2));
    settings_set_acq(&s, 0);
    s.avg = SETTINGS_V_ON | 4;
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
    settings_init(MODE_SCOPE);
    scope_set_range_ch(1, 5);
    settle();
    CHECK(scope_acq() == SCOPE_ACQ_SAMPLE && stored_rec().avg == (SETTINGS_V_ON | 4) && strcmp(mode_text(), "average") == 0);
    CHECK(scope_set_acq(SCOPE_ACQ_PEAK));
    settle();
    CHECK(scope_set_acq(SCOPE_ACQ_SAMPLE));
    settle();
    CHECK(stored_rec().avg == 4 && strcmp(mode_text(), "sample") == 0);
}

// Noise reject, Either and LF reject alone (every other field of the block at its default): kept through saves there too
static void choices_kept(struct settings s) {
    memset(&s.trig, 0, sizeof s.trig);
    settings_trig_set_more(&s.trig, SETTINGS_T_ALL);
    settings_trig_seal(&s.trig);
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
    settings_init(MODE_SCOPE);
    for (int k = 0; k < 2; k++) {
        scope_set_range_ch(1, k ? 5 : 3);
        settle();
        struct settings now_s = stored_rec();
        CHECK(now_s.ch1_range == (k ? 5 : 3) && memcmp(&now_s.trig, &s.trig, sizeof s.trig) == 0);
        CHECK(settings_trig_more(&now_s.trig) == SETTINGS_T_ALL && !now_s.trig_falling && now_s.trig_ac == 1);
    }
}

int main(void) {
    scope_init();
    // A record made under our gateware: Hi-res and 32K, saved, then the unit back on stock's
    memset(ring, 0xFF, sizeof ring);
    struct settings s;
    base_record(&s);
    // and our gateware's trigger: a negative runt between two levels, holdoff 1 ms
    s.trig = (struct settings_trig){.kind = SCOPE_TK_RUNT, .when = SCOPE_WHEN_INSIDE, .nth = 3, .low_ns = 400,
                                    .up_ns = 9000, .hold_ns = 1000000, .level2 = -12};
    s.trig_ac = 1;
    settings_trig_set_more(&s.trig, SETTINGS_T_ALL);
    settings_trig_seal(&s.trig);
    const struct settings_trig trig_was = s.trig;
    CHECK(slog_write(&ring_fl, SETTINGS_VERSION, &s, sizeof s));
    now = 1000;
    settings_init(MODE_SCOPE);
    CHECK(!scope_can_hires() && scope_acq() == SCOPE_ACQ_SAMPLE);
    CHECK(strcmp(mode_text(), "high_resolution") == 0);  // kept, not applied
    struct scope_trigger t;
    scope_trigger(&t);
    CHECK(!scope_can_trig_kinds() && t.kind == SCOPE_TK_EDGE && t.hold_ns == 0 && t.nth == SCOPE_TRIG_NTH_DEFAULT);
    CHECK(!t.nrej && !scope_set_noise_reject(true) && scope_set_noise_reject(false));
    CHECK(t.edge == SCOPE_EDGE_RISE && !scope_set_edge(SCOPE_EDGE_EITHER) && !scope_can_either());
    CHECK(t.coupling == SCOPE_TC_AC && !scope_set_coupling(SCOPE_TC_LFREJ));  // AC meanwhile
    settle();
    printf("under stock, the stored Hi-res and 32K: %s, Acquire byte %02X\n", mode_text(), stored_acq());
    CHECK(stored_acq() == (3 | SETTINGS_A_HRES));  // nothing changed: the ring keeps the record as it was
    // Peak picked: Hi-res given up; Sample again: it stays given up, saved as Sample with the length kept
    CHECK(scope_set_acq(SCOPE_ACQ_PEAK));
    CHECK(strcmp(mode_text(), "peak") == 0);
    settle();
    CHECK(stored_acq() == 3);
    CHECK(scope_set_acq(SCOPE_ACQ_SAMPLE));
    printf("Peak, then Sample: %s, Acquire byte %02X\n", mode_text(), stored_acq());
    CHECK(strcmp(mode_text(), "sample") == 0);
    settle();
    CHECK(stored_acq() == 3);
    // Stock's Edge was never stored over the trigger block: two saves later it is the record's, byte for byte
    struct settings_trig now_trig = stored_trig();
    CHECK(memcmp(&now_trig, &trig_was, sizeof now_trig) == 0);
    printf("under stock, the stored Runt trigger kept: kind %u, holdoff %u ns\n", now_trig.kind,
           (unsigned)now_trig.hold_ns);
    persist_kept();
    choices_kept(s);
    average_kept(s);
    trims_kept_apart(&s);
    later_blocks(s);
    decode_restored();
    ext_block();
    dim_kept();
    interpolation(s, false);
    thin_trace(s, false);
    fine_timebase(s, false);
    positions(false);
    fine_vdiv(s, false);
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
#endif
