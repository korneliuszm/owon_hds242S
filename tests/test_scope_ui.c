// scope_ui.c on scope.c and scope_keys.c with a fake FPGA (as test_scope_keys); Auto Setup, Self calibration, decode,
// references, generator and menus stubbed. Its ui_scope_draw is spy_scope_draw here: the test sees each view drawn.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "autoset.h"
#include "battery.h"
#include "decode_scpi.h"
#include "autouart_app.h"
#include "deepread.h"
#include "gen.h"
#include "gen_ui.h"
#include "keys.h"
#include "lcd.h"
#include "modes.h"
#include "powermgr.h"
#include "refs.h"
#include "refs_app.h"
#include "res.h"
#include "scope.h"
#include "scope_ui.h"
#include "selfcal.h"
#include "selfcal_ui.h"
#include "settings.h"
#include "sysmenu.h"
#include "uart_scpi.h"
#include "ui/menu_scope.h"
#include "ui/scope_screen.h"
#include "ui_time.h"
#include "usb.h"
#include "wav_calc.h"

static int failures, checks;

#define CHECK(cond, ...)                           \
    do {                                           \
        checks++;                                  \
        if (!(cond)) {                             \
            failures++;                            \
            printf("%s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                   \
            printf("\n");                          \
        }                                          \
    } while (0)

// The fake FPGA and board (test_scope_keys.c's)
uint8_t rec_image[0x674];
static uint16_t regs[256];
void fpga_write(uint8_t index, uint16_t value) { regs[index] = value; }
uint16_t fpga_read(uint8_t index) {
    return index == 0x3B || index == 0x4E ? 1 : index == 0x62 || index == 0x63 ? regs[index] : 0;
}
uint32_t board_millis(void) {
    static uint32_t t;
    return t++;
}
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

// What the screen drew last
static ui_scope_view_t drawn;
static unsigned draws;
void spy_scope_draw(const ui_scope_view_t *v, const ui_menu_t *menu) {
    drawn = *v;
    draws++;
    ui_scope_draw(v, menu);
}

// The stubbed neighbours: what the tests steer
static bool autoset_on, selfcal_on, selfcal_box;
static int autoset_cancels, selfcal_keys;
static enum decode_proto proto;

bool autoset_active(void) { return autoset_on; }
void autoset_cancel(void) {
    autoset_on = false;
    autoset_cancels++;
}
void autoset_start(uint32_t now) { (void)now, autoset_on = true; }
bool autoset_poll(uint32_t now, char *toast, size_t n) { return (void)now, (void)toast, (void)n, false; }
int autoset_progress(void) { return 500; }
bool selfcal_active(void) { return selfcal_on; }
void selfcal_cancel(void) { selfcal_on = false; }
bool selfcal_poll(uint32_t now) { return (void)now, false; }
int selfcal_progress(void) { return 500; }
const char *selfcal_title(void) { return "Zero offset 1/10"; }
void selfcal_ui_ask(void) {}
void selfcal_ui_results(void) {}
void selfcal_ui_reset_ask(void) {}
bool selfcal_ui_shown(void) { return selfcal_box; }
void selfcal_ui_key(int key, uint32_t now) { (void)key, (void)now, selfcal_keys++; }
bool selfcal_ui_start(enum selfcal_step step, uint32_t now, bool from_menu) {
    return (void)step, (void)now, (void)from_menu, false;
}
void selfcal_ui_finished(uint32_t now) { (void)now; }
void selfcal_ui_cancelled(void) {}

static uint32_t stat_baud;  // the last decode's rate, for the tag
enum decode_proto decode_proto(void) { return proto; }
void decode_set_proto(enum decode_proto p) { proto = p; }
int decode_capture(void) { return 0; }
static bool log_on;
bool dlog_app_on(void) { return log_on; }
bool dlog_app_set(bool on, uint32_t now) {
    (void)now;
    log_on = on;
    return true;
}
void dlog_app_text(char *out, size_t cap) {
    (void)cap;
    strcpy(out, log_on ? "REC 7" : "");
}
#ifdef BOARD_HDS242S_V12
#include "fft_app.h"
#include "mbdiag.h"
struct mb_stats mb;
bool mb_visible;
bool mb_active(void) { return mb.state == MB_RUN; }
void mb_open(void) { mb_visible = true; }
void mb_draw(void) {}
void mb_key(int key) { if (key == KEY_BACK) mb_visible = false; }
#include "ui/menu_scope.h"
// fft_app.c stubbed: its fields, and the arrows it takes
static int fft_val[FFT_FIELDS], fft_arrows;
int fft_app_get(enum fft_field f) { return fft_val[f]; }
void fft_app_set(enum fft_field f, int v) { fft_val[f] = v; }
void fft_app_poll(uint32_t now) { (void)now; }
bool fft_app_key(int key, unsigned rep) {
    (void)rep;
    if (key != KEY_LEFT && key != KEY_RIGHT && key != KEY_UP && key != KEY_DOWN) return false;
    fft_arrows++;
    return true;
}
static uint8_t fft_h[FFT_COLS];
void fft_app_info(struct fft_info *i) {
    memset(i, 0, sizeof *i);
    i->h = fft_h;
    i->state = FFT_OK;
    i->n = 4096;
    i->rate_hz = 1e6f;
    i->db = true;
    i->top = 20;
}
uint32_t fft_app_rev(void) { return 0; }
#endif
void decode_status(struct decode_status *s) {
    memset(s, 0, sizeof *s);
    s->proto = proto;
    s->baud = stat_baud;
}
unsigned decode_items(const struct dec_item **items) { return *items = 0, 0; }
void decode_item_text(char *out, size_t cap, const struct dec_item *it, enum decode_proto p) {
    (void)cap, (void)it, (void)p, out[0] = 0;
}
void decode_label_text(char *out, size_t cap, const struct dec_label *l, enum decode_proto p) {
    (void)cap, (void)l, (void)p, out[0] = 0;
}
unsigned decode_labels(struct dec_label *out, unsigned max) { return (void)out, (void)max, 0; }
uint32_t decode_baud(void) { return 0; }
void decode_set_baud(uint32_t baud) { (void)baud; }
int decode_source(void) { return 1; }
void decode_set_source(int ch) { (void)ch; }
bool decode_rx(void) { return false; }
void decode_set_rx(bool rx) { (void)rx; }
enum decode_radix decode_radix(void) { return DECODE_HEX; }
void decode_set_radix(enum decode_radix r) { (void)r; }
static int8_t deep[16];
int8_t *deep_buffer(void) { return deep; }
int deep_read(int ch, int8_t *dst, unsigned n) { return (void)ch, (void)dst, (void)n, -1; }
bool res_record_may_read(void) { return false; }
void wav_measure(const int8_t *rec, uint32_t first, uint32_t end, float rate, float vdiv, int pos, struct wav_meas *m) {
    (void)rec, (void)first, (void)end, (void)rate, (void)vdiv, (void)pos;
    memset(m, 0, sizeof *m);
}

enum ref_result refs_app_save(unsigned n, int ch) { return (void)n, (void)ch, REF_OK; }
enum ref_result refs_app_clear(unsigned n) { return (void)n, REF_OK; }
void refs_app_text(char *buf, unsigned n, enum ref_result r, bool saved) { (void)n, (void)r, (void)saved, buf[0] = 0; }
int refs_app_source(void) { return 1; }
void refs_app_set_source(int ch) { (void)ch; }
bool refs_app_shown(unsigned n) { return (void)n, false; }
void refs_app_show(unsigned n, bool on) { (void)n, (void)on; }
uint8_t refs_app_mask(void) { return 0; }
bool refs_app_follows(unsigned n) { return (void)n, false; }
void refs_app_set_follow(unsigned n, bool on) { (void)n, (void)on; }
void refs_app_scale(unsigned n, float *gain, int16_t *from, int16_t *to) { (void)n, *gain = 1, *from = 0, *to = 0; }
bool refs_valid(unsigned n) { return (void)n, false; }
bool refs_read(unsigned n, unsigned off, int8_t *buf, unsigned len) { return (void)n, (void)off, (void)buf, (void)len, false; }
uint32_t refs_signature(void) { return 0; }

enum gen_shape gen_shape_now(void) { return GEN_SINE; }
bool gen_set_arb(int w) { return (void)w, true; }
int gen_arb(void) { return 0; }
bool gen_set_user(void) { return false; }  // no host table here
bool gen_user(void) { return false; }
double gen_out_freq(void) { return 1000; }
bool gen_set_load(unsigned ohm) { return (void)ohm, true; }
unsigned gen_load_ohm(void) { return 0; }
void gen_output(bool on) { (void)on; }
bool gen_is_on(void) { return false; }
bool gen_present(void) { return true; }
bool gen_levels_fixed(void) { return false; }
double gen_freq(void) { return 1000; }
long gen_amplitude_mv(void) { return 1000; }
long gen_offset_mv(void) { return 0; }
int32_t gen_ui_value(uint8_t row) { return (void)row, 0; }
void gen_ui_apply(uint8_t row, int32_t v) { (void)row, (void)v; }
void gen_ui_shape(enum gen_shape s) { (void)s; }

int battery_percent(void) { return 80; }
bool battery_charging(void) { return false; }
bool powermgr_battery_low(void) { return false; }
bool usb_configured(void) { return false; }
bool uart_scpi_host_recent(uint32_t now_ms) { return (void)now_ms, false; }
enum app_mode modes_current(void) { return MODE_SCOPE; }
void modes_send_palette(uint16_t cd) { (void)cd; }
void ui_time_begin(int screen) { (void)screen; }
void ui_time_end(int screen) { (void)screen; }
void lcd_frame_begin(void) {}
void lcd_frame_rows(const uint8_t *rows, unsigned bytes) { (void)rows, (void)bytes; }
void lcd_frame_end(void) {}
void settings_defaults(void) {}
const char sysmenu_defaults_text[] = "Restore defaults?";
void sysmenu_init(const char *version) { (void)version; }
const char *sysmenu_about(void) { return ""; }
bool sysmenu_about_tick(const char *shown) { return (void)shown, false; }
bool sysmenu_get(uint16_t id, int32_t *v) { return (void)id, (void)v, false; }
bool sysmenu_set(uint16_t id, int32_t v) { return (void)id, (void)v, false; }

static uint32_t now = 10000;

// The next frame: past the screen's 50 ms between draws, redrawn even when nothing changed
static void frame(void) {
    now += 60;
    scope_ui_redraw();
    unsigned before = draws;
    scope_ui_poll(now);
    CHECK(draws > before, "a frame at %u ms", (unsigned)now);
}

static void key(int k) {
    now += 60;
    scope_ui_key(k, now);
}

// Back closes the decode table (View back to Strip); Auto Setup and a decoder that is off keep it
static void test_back_table(void) {
    proto = DECODE_UART;
    scope_ui_set_dec_table(true);
    frame();
    CHECK(drawn.dec_table && drawn.key_sel == 0, "the table is shown and owns the arrows");
    key(KEY_BACK);
    frame();
    CHECK(!scope_ui_dec_table() && !drawn.dec_table, "Back: View is Strip again");
    CHECK(drawn.key_sel != 0, "the arrows are the soft key's again");

    scope_ui_set_dec_table(true);
    autoset_on = true;
    key(KEY_BACK);
    CHECK(autoset_cancels == 1 && scope_ui_dec_table(), "Back stops Auto Setup first, the table stays");
    key(KEY_BACK);
    CHECK(!scope_ui_dec_table(), "the next Back closes it");

    scope_ui_set_dec_table(true);
    proto = DECODE_OFF;
    key(KEY_BACK);
    CHECK(scope_ui_dec_table(), "no decoder: no table shown, Back leaves the setting");
    scope_ui_set_dec_table(false);
}

#ifdef BOARD_HDS242S_V12
// The FFT view: shown from the menu row, it owns the arrows until F1-F3 take them, Back closes it
static void test_fft_view(void) {
    scope_ui_set_setting(UI_FFT_SHOW, 1);
    frame();
    CHECK(drawn.fft.on && drawn.fft.state == 1 && drawn.key_sel == 0, "the FFT view is shown and owns the arrows");
    CHECK(!strcmp(drawn.fft.tag, "4096 Hann") && !strcmp(drawn.fft.top, "+20dBV") && !strcmp(drawn.fft.axis[4], "500kHz"),
          "labels: %s %s %s", drawn.fft.tag, drawn.fft.top, drawn.fft.axis[4]);
    int before = fft_arrows;
    key(KEY_LEFT);
    CHECK(fft_arrows == before + 1, "an arrow goes to the FFT view");
    key(KEY_F2);
    frame();
    CHECK(drawn.key_sel != 0, "F2 hands the arrows back to Position");
    before = fft_arrows;
    key(KEY_LEFT);
    CHECK(fft_arrows == before, "and the FFT view no longer takes them");
    key(KEY_BACK);
    frame();
    CHECK(!fft_val[FFT_F_SHOW] && !drawn.fft.on, "Back closes the view");
}
#endif

// The tag: UART's baud in full, CAN's bit rate as the Bit rate menu has it
static void test_tag(void) {
    static const struct {
        enum decode_proto p;
        uint32_t baud;
        const char *tag;
    } t[] = {{DECODE_UART, 115200, "UART 115200"}, {DECODE_CAN, 500000, "CAN 500k"}, {DECODE_CAN, 83333, "CAN 83.333k"},
             {DECODE_CAN, 1000000, "CAN 1M"}, {DECODE_CAN, 1250000, "CAN 1.25M"}, {DECODE_CAN, 0, "CAN"}};
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        proto = t[i].p, stat_baud = t[i].baud;
        frame();
        CHECK(!strcmp(drawn.decode, t[i].tag), "tag \"%s\", want \"%s\"", drawn.decode, t[i].tag);
    }
    proto = DECODE_OFF, stat_baud = 0;
}

// The cards: 4 s after an F-key or arrow, on whatever the clock reads, never after 2^31 ms without a key
static void test_cards_timer(void) {
    frame();
    CHECK(!drawn.cards, "no key yet: no cards");
    key(KEY_F1);
    uint32_t t0 = now;
    frame();
    CHECK(drawn.cards, "F1: the cards");
    now = t0 + 3950 - 60;  // frames 50 ms apart at least
    frame();
    CHECK(drawn.cards, "still at 3.95 s");
    now = t0 + 4000 - 60;
    frame();
    CHECK(!drawn.cards, "gone at 4 s");

    now = t0 + 0x80000000U;  // 24.8 days on, no key meanwhile
    frame();
    CHECK(!drawn.cards, "no cards by themselves after 2^31 ms");
    now = t0 + 0xC0000000U;
    frame();
    CHECK(!drawn.cards, "nor later");

    now = 0xFFFFF800U;  // a key 2 s before the clock wraps
    key(KEY_UP);
    t0 = now;
    now = 0xFFFFFFF0U;
    frame();
    CHECK(drawn.cards, "the cards before the wrap");
    now = t0 + 3000;  // past zero
    frame();
    CHECK(drawn.cards, "and after it");
    now = t0 + 4100;
    frame();
    CHECK(!drawn.cards, "gone 4 s after the key across the wrap");
    now = 10000;
}

// No cards under a message or progress box: the trim results' table reaches into their rows (UI_KEYS_Y)
static void test_cards_boxes(void) {
    selfcal_box = true;  // Trim results: selfcal_ui.c takes the keys, the box stays
    scope_ui_msg("Trim results", "CH1 ...", NULL);
    frame();
    int before = selfcal_keys;
    key(KEY_UP);
    key(KEY_F2);
    frame();
    CHECK(selfcal_keys == before + 2 && drawn.msg_title, "the box has the keys");
    CHECK(!drawn.cards, "an arrow or F-key under the box brings no cards");

    scope_ui_msg_close();
    selfcal_box = false;
    key(KEY_F1);
    frame();
    CHECK(drawn.cards, "the cards up");
    selfcal_box = true;
    scope_ui_msg("Trim results", "CH1 ...", NULL);
    frame();
    CHECK(drawn.msg_title && !drawn.cards, "a box opening takes the cards away");
    scope_ui_msg_close();
    selfcal_box = false;
    frame();
    CHECK(!drawn.cards, "and they stay away once it closes");

    scope_ui_msg("About", "", NULL);  // any key closes this one: that key brings no cards either
    frame();
    key(KEY_F1);
    frame();
    CHECK(!drawn.msg_title && !drawn.cards, "the key that closed the box");

    autoset_on = true;  // the progress box
    key(KEY_F1);
    key(KEY_RIGHT);
    frame();
    CHECK(drawn.prog_title[0] && !drawn.cards, "Auto Setup's box: no cards");
    autoset_on = false;
    frame();
    CHECK(!drawn.cards, "none after it");
}

static struct au_session scan;
static unsigned scans, applied;
bool au_active(void) { return scan.state == AU_READY; }
const struct au_session *au_status(void) { return &scan; }
unsigned au_source(void) { return 1; }
void au_cancel(void) { scan.state = AU_IDLE; }
void au_poll(uint32_t now) { (void)now; }
bool au_start(bool deep) {
    scan = (struct au_session){.state = AU_READY, .id = ++scans, .ch = 1, .deep = deep, .result = {.count = 3}};
    return true;
}
bool au_apply(unsigned id, unsigned i) {
    if (id != scan.id) return false;
    applied = i;
    au_cancel();
    return true;
}

static void test_auto_uart(void) {
    scope_ui_set_setting(UI_DEC_PROTO, 1);  // UART: Auto UART is only on offer there
    for (int pass = 0; pass < 2; pass++) {
        key(KEY_F4);
        key(KEY_F3);
        key(KEY_UP);  // last row of Decode
#ifdef BOARD_HDS242S_V12
        key(KEY_UP);  // V12: Diagnostics follows Auto UART
#endif
        key(KEY_F1);
        key(pass ? KEY_F2 : KEY_F1);
        CHECK(au_active() && scan.deep == (bool)pass, "scan from Decode");
        key(KEY_F2);
        key(KEY_F4);
        CHECK(scans == (unsigned)pass + 1, "Next and Details reuse the record");
        key(pass ? KEY_F1 : KEY_BACK);
        CHECK(!au_active() && applied == (pass ? 2U : 0U), "Back or Apply second candidate");
    }
}

// On Decode's Protocol row F1 is Auto UART (UART, RS-232), F2 the previous protocol and F3 the next
static void test_auto_uart_f1(void) {
    scope_ui_set_setting(UI_DEC_PROTO, 1);
    key(KEY_F4);
    key(KEY_F3);  // Decode, its Protocol row selected
    unsigned before = scans;
    key(KEY_F3);
    CHECK(scope_ui_setting(UI_DEC_PROTO) == 2 && scans == before, "F3 steps the protocol on");
    scope_ui_set_setting(UI_DEC_PROTO, 1);
    key(KEY_F2);
    CHECK(scope_ui_setting(UI_DEC_PROTO) == 0, "F2 steps it back");
    scope_ui_set_setting(UI_DEC_PROTO, 1);
    key(KEY_F1);  // the Auto UART screen
    key(KEY_F1);  // its Quick Scan
    CHECK(au_active(), "F1 opens Auto UART");
    key(KEY_BACK);
    key(KEY_BACK);
    key(KEY_F4);
    key(KEY_F3);
    key(KEY_F1);
    before = scans;
    key(KEY_F4);  // Back while there are no results
    key(KEY_F1);
    CHECK(scans == before, "F4 leaves Auto UART");
    key(KEY_BACK);
    key(KEY_BACK);
    key(KEY_F4);
    key(KEY_F3);
    key(KEY_F1);
    key(KEY_F1);
    key(KEY_UP);  // of three candidates: the last
    key(KEY_F1);
    CHECK(applied == 3, "Up selects a candidate");
    scope_ui_set_setting(UI_DEC_PROTO, 2);  // I2C: no Auto UART, F1 is blank
    key(KEY_F4);
    key(KEY_F3);
    key(KEY_F1);
    CHECK(!au_active() && scope_ui_setting(UI_DEC_PROTO) == 2, "F1 does nothing elsewhere");
    key(KEY_F3);
    CHECK(scope_ui_setting(UI_DEC_PROTO) == 3, "F3 steps the protocol on elsewhere");
    key(KEY_F2);
    key(KEY_F2);
    CHECK(scope_ui_setting(UI_DEC_PROTO) == 1, "F2 steps back there too");
    key(KEY_BACK);
    key(KEY_BACK);
    scope_ui_set_setting(UI_DEC_PROTO, 0);
}

int main(void) {
    scope_init();
    scope_ui_init("test");
    frame();
    test_back_table();
    test_tag();
    test_cards_timer();
    test_cards_boxes();
    test_auto_uart();
    test_auto_uart_f1();
#ifdef BOARD_HDS242S_V12
    test_fft_view();
    proto = DECODE_UART;
    CHECK(!scope_ui_setting_enabled(UI_DEC_DIAG), "diagnostics requires Modbus");
    proto = DECODE_MODBUS;
    CHECK(scope_ui_setting_enabled(UI_DEC_DIAG), "diagnostics available on Modbus");
    key(KEY_SYSTEM);
    for (unsigned i = 0; i < 6; i++) key(KEY_DOWN);
    key(KEY_RIGHT);
    key(KEY_UP);  // wrap from Protocol to Diagnostics
    key(KEY_F1);
    CHECK(mb_visible, "Decode > Diagnostics opens its own view");
    key(KEY_BACK);
    CHECK(!mb_visible && !scope_ui_state(), "Back leaves Diagnostics and the menu");
#endif
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
