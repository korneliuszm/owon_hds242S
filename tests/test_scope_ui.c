// scope_ui.c on scope.c and scope_keys.c with a fake FPGA (as test_scope_keys); Auto Setup, Self calibration, decode,
// generator and menus stubbed, refs_app.c real on references in RAM. Its ui_scope_draw is spy_scope_draw here: the test
// sees each view drawn, every band of a frame alike. Span Record read again after a pan; under our backend (the fake's
// IDs) the references in the gateware's slots, and all on the frame with its trace layer off.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "autoset.h"
#include "battery.h"
#include "timebase.h"
#include "decode_scpi.h"
#include "deepread.h"
#include "gateware_ui.h"
#include "gen.h"
#include "gen_ui.h"
#include "gwinstall.h"
#include "keys.h"
#include "lcd.h"
#include "modes.h"
#include "powermgr.h"
#include "refs.h"
#include "refs_app.h"
#include "res.h"
#include "scope.h"
#include "scope_keys.h"
#include "scope_ui.h"
#include "selfcal.h"
#include "selfcal_ui.h"
#include "settings.h"
#include "sysmenu.h"
#include "trigout.h"
#include "uart_scpi.h"
#include "ui/menu_scope.h"
#include "ui/scope_screen.h"
#include "ui_time.h"
#include "usb.h"
#include "vdiv.h"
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
static bool ours;          // our gateware's IDs and map: scope_init picks its backend
static unsigned ref_data;  // REF_DATA (DB) writes
static uint16_t acq_status;  // ours: ACQ_STATUS (1A); 0 never ready
// Ours with segments: a ring of 26 slots, `seg_total` taken, one every 1234567 clocks of 8 ns
static bool seg_core, uart_core, i2c_core;
static unsigned seg_held;
static uint32_t seg_total;
static uint16_t seg_entry(uint16_t at) {  // the raw entry of a slot: word 0 first, 1 to 3 the stamp, 4 and 5 SUB, 6 FRAC
    unsigned slot = ~(at >> 3) & 0xFFU, w = at & 7U, newest = (seg_total - 1U) % 26U;
    uint64_t stamp = (uint64_t)(seg_total - (newest + 26U - slot) % 26U) * 1234567U;
    return w >= 1 && w <= 3 ? (uint16_t)(stamp >> (16 * (w - 1U))) : w == 5 ? 0x8000 : 0;
}
void fpga_write(uint8_t index, uint16_t value) {
    regs[index] = value;
    ref_data += index == 0xDB;
}
uint16_t fpga_read(uint8_t index) {
    if (ours && (index == 0x00 || index == 0x04 || index == 0x49 || index == 0x05))
        return index == 0x00 ? 0x4648 : index == 0x04 ? 0x4453 : 1;
    if (ours && index == 0x1A) return acq_status;
    if (ours && seg_core && index == 0x0F) return (uint16_t)(511 | (uart_core ? 1024 : 0) | (i2c_core ? 8192 : 0));
    if (ours && seg_core && index == 0x24) return (uint16_t)((seg_total - 1U) % 26U << 8 | seg_held);
    if (ours && seg_core && index == 0x2A) return (uint16_t)seg_total;
    if (ours && seg_core && index == 0x2B) return (uint16_t)(seg_total >> 16);
    if (ours && seg_core && index == 0x71) return seg_entry(regs[0x70]++);
    return index == 0x3B || index == 0x4E ? 1 : index == 0x62 || index == 0x63 || index == 0x03 ? regs[index] : 0;
}
static uint32_t clock_ms;  // a millisecond a call; a test may jump it
uint32_t board_millis(void) { return clock_ms++; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

// What the screen drew last; a band whose view differs from its frame's first (paint must be pure)
static ui_scope_view_t drawn;
static const ui_menu_t *drawn_menu;
static unsigned draws, band, bands_differ;
void spy_scope_draw(const ui_scope_view_t *v, const ui_menu_t *menu) {
    if (band++ && memcmp(&drawn, v, sizeof drawn)) bands_differ++;
    drawn = *v;
    drawn_menu = menu;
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
static bool fpga_on, fpga_box;  // the FPGA image's install, its box
static int fpga_keys;
bool gateware_ui_writing(void) { return fpga_on; }
void gwi_status(struct gwi_status *st) { *st = (struct gwi_status){.state = GWI_BUSY, .target = GWI_FREEHDS, .permille = 500, .msg = ""}; }
void gateware_ui_ask(void) {}
bool gateware_ui_shown(void) { return fpga_box; }
void gateware_ui_key(int key, uint32_t now) { (void)key, (void)now, fpga_keys++; }
void gateware_ui_poll(void) {}

static uint32_t stat_baud;  // the last decode's rate, for the tag
static bool stat_inv;       // and that CAN read the other way round
static unsigned nlabels, label_w = 10;  // and its frames in view, LABEL_W columns each from 0
enum decode_proto decode_proto(void) { return proto; }
void decode_set_proto(enum decode_proto p) { proto = p; }
static unsigned decodes;  // decode_capture calls
int decode_capture(void) {
    decodes++;
    return 0;
}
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
// xy_app.c stubbed: its fields, the arrows it takes and the cancel
#include "xy_app.h"
static int xy_val[XY_FIELDS], xy_arrows;
int xy_app_get(enum xy_field f) { return xy_val[f]; }
bool xy_app_set(enum xy_field f, int v) { return xy_val[f] = v, true; }
void xy_app_cancel(void) { xy_val[XY_F_MODE] = XY_OFF; }
bool xy_app_borrowing(void) { return xy_val[XY_F_MODE] == XY_TESTER; }
bool xy_app_key(int key) {
    if (key != KEY_LEFT && key != KEY_RIGHT && key != KEY_UP && key != KEY_DOWN) return false;
    xy_arrows++;
    return true;
}
void xy_app_info(struct xy_info *i) { memset(i, 0, sizeof *i), i->mode = (uint8_t)xy_val[XY_F_MODE]; }
uint32_t xy_app_rev(void) { return 0; }
void xy_app_poll(uint32_t now) { (void)now; }
#endif
void decode_status(struct decode_status *s) {
    memset(s, 0, sizeof *s);
    s->proto = proto;
    s->baud = stat_baud;
    s->inverted = stat_inv;
    if (nlabels) s->state = DECODE_OK;
}
unsigned decode_items(const struct dec_item **items) { return *items = 0, 0; }
void decode_item_text(char *out, size_t cap, const struct dec_item *it, enum decode_proto p) {
    (void)cap, (void)it, (void)p, out[0] = 0;
}
void decode_label_text(char *out, size_t cap, const struct dec_label *l, enum decode_proto p) {
    (void)cap;
    strcpy(out, p == DECODE_I2C ? "50W" : p != DECODE_CAN ? "4F" : l->value % 4 == 0 ? "ID123" : l->value % 4 == 3 ? "CK62E2" : "48");
}
unsigned decode_labels(struct dec_label *out, unsigned max) {
    unsigned n = nlabels < max ? nlabels : max;
    for (unsigned i = 0; i < n; i++) out[i] = (struct dec_label){.x0 = (uint16_t)(i * 12), .x1 = (uint16_t)(i * 12 + label_w - 1), .value = i};
    return n;
}
uint32_t decode_baud(void) { return 0; }
void decode_set_baud(uint32_t baud) { (void)baud; }
static bool auto_rate = true;
bool decode_serial_auto(void) { return auto_rate; }
static int sda = 1;
int decode_sda(void) { return sda; }
void decode_set_sda(int ch) { sda = ch; }
int decode_source(void) { return 1; }
void decode_set_source(int ch) { (void)ch; }
bool decode_rx(void) { return false; }
void decode_set_rx(bool rx) { (void)rx; }
enum decode_radix decode_radix(void) { return DECODE_HEX; }
void decode_set_radix(enum decode_radix r) { (void)r; }
static int8_t deep[DEEP_BUF_LEN];
static bool may_read;  // the record buffer free
static unsigned deep_reads;
static uint32_t read_end;  // where the last Span Record read ended
int8_t *deep_buffer(void) { return deep; }
bool deep_measure(int ch, uint32_t first, uint32_t end, float rate, float vdiv, int pos, struct wav_meas *m) {
    (void)ch, (void)first, (void)rate, (void)vdiv, (void)pos;
    deep_reads++;
    read_end = end;
    memset(m, 0, sizeof *m);
    return true;
}
bool res_record_may_read(void) { return may_read; }
// refs.h over RAM (test_refs.c covers the flash)
static int8_t ref_pts[REF_SLOTS][REF_POINTS];
static struct ref_info ref_inf[REF_SLOTS];
static bool ref_held[REF_SLOTS];
static uint32_t ref_sig = 1;
bool refs_valid(unsigned n) { return n < REF_SLOTS && ref_held[n]; }
bool refs_info(unsigned n, struct ref_info *i) {
    if (!refs_valid(n)) return false;
    *i = ref_inf[n];
    return true;
}
enum ref_result refs_save(unsigned n, const struct ref_info *i, const int8_t *pts) {
    memcpy(ref_pts[n], pts, REF_POINTS);
    ref_inf[n] = *i;
    ref_held[n] = true;
    ref_sig++;
    return REF_OK;
}
enum ref_result refs_clear(unsigned n) {
    ref_held[n] = false;
    ref_sig++;
    return REF_OK;
}
bool refs_read(unsigned n, unsigned off, int8_t *buf, unsigned len) {
    if (!refs_valid(n) || off + len > REF_POINTS) return false;
    memcpy(buf, ref_pts[n] + off, len);
    return true;
}
uint32_t refs_signature(void) { return ref_sig; }

enum gen_shape gen_shape_now(void) { return GEN_SINE; }
bool gen_set_arb(int w) { return (void)w, true; }
int gen_arb(void) { return 0; }
bool gen_set_user(void) { return false; }  // no host table here
bool gen_user(void) { return false; }
double gen_out_freq(void) { return 1000; }
bool gen_set_load(unsigned ohm) { return (void)ohm, true; }
unsigned gen_load_ohm(void) { return 0; }
void gen_output(bool on) { (void)on; }
static bool gen_on;
static int lent;
bool gen_is_on(void) { return gen_on; }
bool gen_can_lend(void) { return true; }
bool gen_ramping(void) { return false; }
void gen_wait(void) {}
int gen_lent(void) { return lent; }
bool gen_lend(int mv) { return mv && gen_on ? false : (lent = mv, true); }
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
void lcd_frame_begin(void) { band = 0; }
void lcd_frame_rows(const uint8_t *rows, unsigned bytes) { (void)rows, (void)bytes; }
void lcd_frame_end(void) { band = 0; }  // V12 paints once more to count, before the next begin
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
static void test_xy_tester(void) {
    scope_ui_set_setting(UI_XY_MODE, XY_TESTER);
    int arrows = xy_arrows;
    scope_ui_key(KEY_LEFT, 0);
    CHECK(xy_arrows == arrows + 1 && xy_val[XY_F_MODE] == XY_TESTER, "the tester takes its arrows");
    scope_ui_key(KEY_F1, 0);
    CHECK(xy_val[XY_F_MODE] == XY_OFF, "F1 leaves the tester");
    scope_ui_set_setting(UI_XY_MODE, XY_TESTER);
    scope_ui_key(KEY_BACK, 0);
    CHECK(xy_val[XY_F_MODE] == XY_OFF, "Back leaves the tester");
}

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
        bool inv;
    } t[] = {{DECODE_UART, 115200, "UART 115200", false}, {DECODE_CAN, 500000, "CAN 500k", false},
             {DECODE_CAN, 83333, "CAN 83.333k", false}, {DECODE_CAN, 1000000, "CAN 1M", false},
             {DECODE_CAN, 1250000, "CAN 1.25M", false}, {DECODE_CAN, 0, "CAN", false},
             {DECODE_CAN, 500000, "CAN 500k inv", true}, {DECODE_CAN, 123456, "CAN 123.456k inv", true}};
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        proto = t[i].p, stat_baud = t[i].baud, stat_inv = t[i].inv;
        frame();
        CHECK(!strcmp(drawn.decode, t[i].tag), "tag \"%s\", want \"%s\"", drawn.decode, t[i].tag);
    }
    proto = DECODE_OFF, stat_baud = 0, stat_inv = false;
}

// Running, the frames are listed from column 80, or from the end of a longer tag: the first one never lies under it
static void test_list(void) {
    static const struct {
        enum decode_proto p;
        uint32_t baud;
    } t[] = {{DECODE_IR, 0}, {DECODE_UART, 9600}, {DECODE_RS232, 921600}, {DECODE_MODBUS, 115200}, {DECODE_CAN, 83333}};
    struct scope_info si;
    scope_info(&si);
    CHECK(si.running, "running");
    nlabels = 20;
    unsigned longer = 0;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        proto = t[i].p, stat_baud = t[i].baud;
        frame();
        int first = ui_scope_dec_first(drawn.decode), want = first > 80 ? first : 80, n = drawn.nlabels;
        longer += first > 80;
        CHECK(n >= (proto == DECODE_CAN ? 5 : 8) && n < 20 && drawn.labels[0].x0 == want, "%s: %d frames from %d", drawn.decode, n, drawn.labels[0].x0);
        CHECK(drawn.labels[n - 1].x1 <= 299 && drawn.labels[n - 1].x1 + (proto == DECODE_CAN ? 45 : 23) > 299, "%s: to %d", drawn.decode, drawn.labels[n - 1].x1);
        for (int k = 0; k < n; k++) {  // every text fits its box, and no box runs into the next
            const ui_dec_label_t *l = &drawn.labels[k];
            CHECK(gfx_text_width(l->text, &font_small) + 2 <= l->x1 - l->x0 + 1, "%s: %s in %d-%d", drawn.decode, l->text, l->x0, l->x1);
            CHECK(!k || l->x0 == l[-1].x1 + 3, "%s: box %d at %d", drawn.decode, k, l->x0);
        }
    }
    CHECK(longer > 0, "a tag past column 80");
    proto = DECODE_OFF, stat_baud = 0, nlabels = 0;
}

// Stopped, an I2C address without room for its R or W stands alone; with room, or running, it has it
static void test_narrow_address(void) {
    int full = gfx_text_width("50W", &font_small) + 2, bare = gfx_text_width("50", &font_small) + 2;
    CHECK(bare < full, "%d %d", bare, full);
    proto = DECODE_I2C, nlabels = 1, label_w = 10;
    frame();
    CHECK(!strcmp(drawn.labels[0].text, "50W"), "running: %s", drawn.labels[0].text);
    scope_run(false);
    for (int w = bare; w <= full; w++) {
        label_w = (unsigned)w;
        frame();
        CHECK(!strcmp(drawn.labels[0].text, w < full ? "50" : "50W"), "%d columns: %s", w, drawn.labels[0].text);
    }
    scope_run(true);
    proto = DECODE_OFF, nlabels = 0, label_w = 10;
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

// An FPGA image being written: its box, and no key does anything, Back included
static void test_fpga_install(void) {
    fpga_on = true;
    bool running = drawn.running;
    key(KEY_BACK);
    key(KEY_PLAY);
    key(KEY_SYSTEM);
    frame();
    CHECK(!strcmp(drawn.prog_title, "Writing the FPGA image") && drawn.progress == 500 && !drawn.cards, "the progress box");
    CHECK(drawn.running == running && scope_ui_state() == 0 && scope_ui_busy() && fpga_on, "the keys do nothing");
    fpga_on = false;
    fpga_box = true;
    scope_ui_msg("FPGA image", "done", NULL);
    key(KEY_F1);
    CHECK(fpga_keys == 1, "its box has the keys");
    fpga_box = false;
    scope_ui_msg_close();
    frame();
    CHECK(!drawn.prog_title[0], "gone");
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

// Decode's Protocol row keys as every choice row: F1 next, F2 previous
static void test_protocol_keys(void) {
    scope_ui_set_setting(UI_DEC_PROTO, 1);
    key(KEY_F4);
    key(KEY_F3);  // Decode, its Protocol row selected
    key(KEY_F1);
    CHECK(scope_ui_setting(UI_DEC_PROTO) == 2, "F1 steps the protocol on");
    key(KEY_F2);
    CHECK(scope_ui_setting(UI_DEC_PROTO) == 1, "F2 steps it back");
    key(KEY_BACK);
    key(KEY_BACK);
    scope_ui_set_setting(UI_DEC_PROTO, 0);
}

// Span Record: the stopped record read whole, once a stop, a pan or not
static void test_span_record(void) {
    scope_run(false);
    scope_ui_set_span_record(true);
    may_read = true;
    deep_reads = 0;
    for (int k = 0; k < 3; k++, now += 500) frame();
    CHECK(deep_reads == 1 && read_end == 8000 && drawn.meas_record, "the record read once: %u reads", deep_reads);
    scope_set_hoff(100);
    for (int k = 0; k < 3; k++, now += 500) frame();
    CHECK(deep_reads == 1, "panned: %u reads", deep_reads);
    scope_set_hoff(0);
    scope_ui_set_span_record(false);
    may_read = false;
    scope_run(true);
}

// Under our backend: scope_ui.c's fill through refs_app_layer puts R1 and R2 in the slots (600 REF_DATA writes,
// REF_SHOW 3) and R3 on the frame; a Single armed turns the trace layer off: all three on the frame, REF_SHOW 0,
// nothing loaded; back on, the slots again without a load
static void test_refs_ours(void) {
    ours = true;
    scope_init();
    scope_ui_init("test");
    for (unsigned n = 0; n < 3; n++) {
        int8_t pts[REF_POINTS];
        memset(pts, (int)(20 * n) - 20, sizeof pts);
        struct ref_info i = {0, 1, 4, 0, 9, 0, 0, 0, 0};
        CHECK(refs_save(n, &i, pts) == REF_OK, "R%u saved", n + 1);
        refs_app_show(n, true);
    }
    ref_data = 0;
    frame();
    CHECK(drawn.refs == 7 && drawn.ref_below == 3 && regs[0xD9] == 3 && ref_data == 600,
          "R1-R3: below %02X, REF_SHOW %u, %u REF_DATA writes", drawn.ref_below, regs[0xD9], ref_data);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    frame();
    CHECK(regs[0x03] == 1 && drawn.ref_below == 0 && regs[0xD9] == 0 && ref_data == 600,
          "the layer off: below %02X, REF_SHOW %u", drawn.ref_below, regs[0xD9]);
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    frame();
    CHECK(regs[0x03] == 3 && drawn.ref_below == 3 && regs[0xD9] == 3 && ref_data == 600,
          "the layer on: below %02X, REF_SHOW %u, %u writes", drawn.ref_below, regs[0xD9], ref_data);
    for (unsigned n = 0; n < 3; n++) refs_app_show(n, false);
    ours = false;
}

// Review of 316c12f7: the decoder's tick reads no record while a capture over the shown one runs (ours, 64K) or a Stop
// waits for it; the fake's ACQ_STATUS never says ready, so it does run once the scope is stopped
static void test_decode_busy(void) {
    clock_ms = now;  // V12 decodes only from 4 s after power-on (board_millis)
    ours = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    proto = DECODE_UART;
    scope_set_sweep(SCOPE_SWEEP_SINGLE);  // 64K
    for (int k = 0; k < 2000 && !scope_busy_ms(); k++) scope_poll();  // the attenuators settle (a ms a clock read)
    decodes = 0;
    for (int k = 0; k < 6; k++, now += 500) frame();
    CHECK(scope_busy_ms() && decodes == 0, "running: %u decodes during the capture", decodes);
    scope_run(false);
    struct scope_info si;
    scope_info(&si);
    for (int k = 0; k < 4; k++, now += 500) frame();
    CHECK(si.stopping && decodes == 0, "a Stop waiting: %u decodes", decodes);
    scope_run(false);
    for (int k = 0; k < 2; k++, now += 500) frame();
    CHECK(decodes > 0, "stopped: %u decodes", decodes);
    proto = DECODE_OFF;
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    ours = false;
}

// Review of c322ef60: a Stop that waits says so, armed with no trigger (Normal past its time) or finishing a capture
static void test_stop_toast(void) {
    ours = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    acq_status = 3;  // armed, no trigger
    for (int k = 0; k < 2000 && !scope_busy_ms(); k++) scope_poll();
    clock_ms += scope_fresh_ms() + 100;
    CHECK(scope_busy_ms() == UINT32_MAX, "armed past its time: %u ms", (unsigned)scope_busy_ms());
    scope_run(false);
    frame();
    CHECK(!strcmp(drawn.toast, "Waiting for trigger: Stop again to end"), "toast '%s'", drawn.toast);
    scope_run(false);
    frame();
    scope_set_sweep(SCOPE_SWEEP_AUTO);  // runs: the capture's own time, so the Stop says it is finishing
    for (int k = 0; k < 2000 && !scope_busy_ms(); k++) scope_poll();
    now += 2000;  // the last toast gone
    frame();
    scope_run(false);
    frame();
    CHECK(!strcmp(drawn.toast, "Waiting for capture: Stop again to end"), "toast '%s'", drawn.toast);
    scope_run(false);
    acq_status = 0;
    ours = false;
}

// Segments: their line while they run and stopped, Up and Down through them in Trigger mode, each decoded anew
// The top bar's rate: whole from 10 up unless an exact half, one decimal below (owner, 2026-12-20)
// A progress notice gives way to another toast while it is up, and replaces its own (FPGA install, owner 2026-12-21)
static void test_toast_free(void) {
    scope_ui_toast("Battery low", 100000);
    CHECK(!scope_ui_toast_free(100500) && scope_ui_toast_free(101600), "another toast up, then gone");
    scope_ui_toast("FPGA update 10 %: leave it on", 102000);
    CHECK(scope_ui_toast_free(102100), "its own notice may be replaced");
}

static void test_rate_shown(void) {
    ours = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    static const struct { double s; const char *want; } t[] = {
        {1e-6, "250MS/s"}, {20e-6, "62.5MS/s"}, {50e-6, "31MS/s"}, {100e-6, "18MS/s"}, {200e-6, "9.6MS/s"}, {1e-3, "2MS/s"}};
    for (unsigned k = 0; k < sizeof t / sizeof t[0]; k++) {
        scope_set_timebase(timebase_find(t[k].s));
        for (int n = 0; n < 50; n++) scope_poll();
        frame();
        CHECK(!strcmp(drawn.rate, t[k].want), "%g s/div: '%s', not '%s'", t[k].s, drawn.rate, t[k].want);
    }
    ours = false;
}

static void test_segments(void) {
    ours = seg_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    CHECK(scope_can_segments() && scope_set_segments_n(3) && scope_set_segments(true), "25 segments");
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    acq_status = 3;
    for (int k = 0; k < 2000; k++) scope_poll();
    seg_held = 12, seg_total = 12;
    frame();
    CHECK(!strcmp(drawn.seg, "12/25"), "running: '%s'", drawn.seg);
    seg_held = 25, seg_total = 4120;
    frame();
    CHECK(!strcmp(drawn.seg, "25 of 4120"), "a ring that went round: '%s'", drawn.seg);
    proto = DECODE_UART;
    scope_run(false);
    frame();
    CHECK(!strcmp(drawn.seg, "25/25  237.0369ms  +9.8765ms"), "stopped: '%s'", drawn.seg);
    if (sk_focus() != SK_TRIG) key(KEY_F3);
    unsigned before = decodes;
    key(KEY_UP);  // the newest already
    frame();
    CHECK(decodes == before && !strncmp(drawn.seg, "25/25", 5), "past the last: '%s', %u decodes", drawn.seg, decodes - before);
    key(KEY_DOWN);
    frame();
    CHECK(!strncmp(drawn.seg, "24/25  227.1603ms  +", 20) && decodes == before + 1, "Down: '%s', %u decodes", drawn.seg,
          decodes - before);
    CHECK(scope_segment_show(1, true), "all");
    frame();
    CHECK(!strcmp(drawn.seg, "1/25  0.000" UI_MICRO "s") && scope_ui_setting(UI_ACQ_SEG_SHOW) == 1, "the oldest: '%s'", drawn.seg);
    scope_ui_set_setting(UI_ACQ_SEG_SHOW, 0);
    CHECK(scope_ui_setting(UI_ACQ_SEG_SHOW) == 0 && scope_ui_setting(UI_ACQ_SEGS) == 4, "Show One, Segments 25");
    scope_ui_set_setting(UI_ACQ_SEGS, 7);
    CHECK(scope_segments_value(scope_segments()) == 200 && scope_segments_on(), "Segments 200");
    scope_ui_set_setting(UI_ACQ_SEGS, 0);
    CHECK(!scope_segments_on() && scope_ui_setting(UI_ACQ_SEGS) == 0, "Segments Off");
    scope_set_segments_n(SCOPE_SEGS_DEFAULT);
    proto = DECODE_OFF;
    acq_status = 0;
    ours = seg_core = false;
}

// The generator as the trigger's source and Trigger out: the rows' steps past what isn't there, what is refused and why
static void test_trigger_out(void) {
    clock_ms = now;  // the menu's toasts are timed by board_millis
    ours = seg_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    frame();
    const ui_page_t *p = &ui_trigger_menu;
    CHECK(!strcmp(p->items[p->count - 1].name, "Trigger out"), "the page's last row: %s", p->items[p->count - 1].name);
    scope_ui_set_setting(UI_TRIG_SOURCE, 1);  // Next from CH1, CH2 off
    struct scope_trigger t;
    scope_trigger(&t);
    frame();
    CHECK(t.gen && scope_ui_setting(UI_TRIG_SOURCE) == 2 && !scope_ui_setting_enabled(UI_TRIG_LEVEL), "Gen");
    CHECK(drawn.trig_gen && !strcmp(drawn.trig_level, "Gen") && !strncmp(drawn.key_value[2], "Gen ", 4), "shown as '%s', '%s'",
          drawn.trig_level, drawn.key_value[2]);
    if (sk_focus() != SK_TRIG) key(KEY_F3);
    key(KEY_UP);
    frame();
    CHECK(!strcmp(drawn.toast, "Trigger source Gen: no level"), "toast '%s'", drawn.toast);
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_PULSE);
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_NTH, "Next from Edge: Nth edge");
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_TIMEOUT);
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_EDGE, "Previous from it: Edge");
    scope_ui_set_setting(UI_TRGOUT, TRIGOUT_COMP);
    CHECK(trigout() == TRIGOUT_COMP && (regs[0x3C] & 3) == 1 && regs[0x3D] == 625, "Comp: %04X", regs[0x3C]);
    scope_ui_set_setting(UI_TRGOUT, TRIGOUT_GEN);
    frame();
    CHECK(trigout() == TRIGOUT_COMP && !strcmp(drawn.toast, "Source Gen or Gen Out, not both"), "toast '%s'", drawn.toast);
    scope_ui_set_setting(UI_TRIG_SOURCE, 1);  // Previous from Gen, CH2 off
    CHECK(scope_ui_setting(UI_TRIG_SOURCE) == 0, "back to CH1");
    gen_on = true;
    scope_ui_set_setting(UI_TRGOUT, TRIGOUT_GEN);
    frame();
    CHECK(trigout() == TRIGOUT_COMP && !strcmp(drawn.toast, "Switch Gen Out off first"), "toast '%s'", drawn.toast);
    gen_on = false;
    scope_ui_set_setting(UI_TRGOUT, TRIGOUT_GEN);
    CHECK(trigout() == TRIGOUT_GEN && lent == 3300, "lent %d", lent);
    scope_ui_set_setting(UI_TRIG_SOURCE, 1);  // Gen refused: round to CH1, not stuck
    CHECK(scope_ui_setting(UI_TRIG_SOURCE) == 0, "CH1 still");
    trigout_end();
    CHECK(!lent && (regs[0x3C] & 3) == 0, "ended");
    ours = seg_core = false;
    scope_init();
    scope_ui_init("test");
    frame();
    CHECK(p->count == 8 && strcmp(p->items[p->count - 1].name, "Trigger out"), "stock's gateware: without");
}

// Trigger, Type UART: offered only with the image that has it; its rows' values, which are muted, and the words in the
// top bar and the toast while no baud rate is known, the rate is too high or Parity has no parity bit to look at
static const char *row_value(uint16_t id) {
    static char buf[24];
    for (unsigned i = 0; i < ui_trigger_menu.count; i++) {
        if (ui_trigger_menu.items[i].id == id) {
            return ui_menu_value(drawn_menu, &ui_trigger_menu.items[i], buf);
        }
    }
    return "no row";
}

static void test_uart_trigger(void) {
    clock_ms = now;
    ours = seg_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_SERIAL);
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_EDGE, "an older image: none");
    uart_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    scope_set_coupling(SCOPE_TC_AC);
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_SERIAL);
    frame();
    CHECK(drawn.trig_kind == SCOPE_TK_SERIAL && !strcmp(drawn.trig_level, "No baud") && !strncmp(drawn.toast, "No baud rate yet", 16),
          "'%s', toast '%s'", drawn.trig_level, drawn.toast);
    CHECK((regs[0x30] & 0xFF70) == 0, "the start bit's edge meanwhile: %04X", regs[0x30]);
    struct scope_serial_line l = {115200, 8, 0, false};
    scope_set_serial_line(&l);
    frame();
    CHECK((regs[0x30] & 0xFF71) == 0x70 && regs[0x37] == 0x3D12 && regs[0x38] == 4 && regs[0x3F] == 0x1B00 && strcmp(drawn.trig_level, "No baud"),
          "%04X, T2 %04X%04X, %04X", regs[0x30], regs[0x38], regs[0x37], regs[0x3F]);
    // Normal without a trigger: with Auto a hint after 3 s, said once; with a rate set none
    enum scope_sweep swept = (enum scope_sweep)scope_ui_setting(UI_TRIG_SWEEP);
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
    for (int k = 0; k < 2; k++) {
        unsigned hints = 0;
        auto_rate = false;
        frame();  // the wait begins below
        auto_rate = k == 0;
        bool shown = false;
        for (uint32_t from = now; now - from < 8000; now += 100, clock_ms += 160) {  // frame() adds 60
            frame();
            bool hint = !strncmp(drawn.toast, "No trigger: Force", 17);
            CHECK(!hint || now - from >= 3000, "said after %u ms", (unsigned)(now - from));
            hints += hint && !shown;
            shown = hint;
        }
        CHECK(hints == (k == 0), "%u hints with %s", hints, k ? "a rate set" : "Auto");
        // A trigger and the next wait: not said again. Another rate: once more
        for (int again = 0; again < 2; again++) {
            struct scope_serial_line m = l;
            m.baud = 9600;
            if (again) scope_set_serial_line(&m);
            else scope_set_sweep(SCOPE_SWEEP_NORMAL);
            acq_status = again ? 0 : 0x1D;
            for (int j = 0; j < 5; j++) frame(), scope_poll();
            acq_status = 0;
            hints = 0, shown = false;
            for (uint32_t from = now; now - from < 8000; now += 100, clock_ms += 160) {
                frame();
                bool hint = !strncmp(drawn.toast, "No trigger: Force", 17);
                hints += hint && !shown;
                shown = hint;
            }
            CHECK(hints == (unsigned)(again && k == 0), "%u hints, again %d", hints, again);
        }
    }
    auto_rate = true;
    scope_set_sweep(swept);
    CHECK(scope_ui_setting_enabled(UI_SER_VALUE) && !scope_ui_setting_enabled(UI_SER_IDLE), "Value, no Idle");
    scope_ui_set_setting(UI_SER_VALUE, 0x41);
    CHECK(!strcmp(row_value(UI_SER_VALUE), "0x41") && !strcmp(row_value(UI_SER_BURST), "OFF"), "in hex, OFF");
    scope_ui_set_setting(UI_SER_BASE, 1);
    CHECK(!strcmp(row_value(UI_SER_VALUE), "'A'"), "a character");
    scope_ui_set_setting(UI_SER_VALUE, 0x0D);
    CHECK(!strcmp(row_value(UI_SER_VALUE), "0x0D"), "one that doesn't print");
    scope_ui_set_setting(UI_SER_QUAL, SCOPE_SQ_LESS);
    scope_ui_set_setting(UI_SER_BURST, 3);
    scope_ui_set_setting(UI_SER_IDLE, 2000);
    CHECK(scope_ui_setting_enabled(UI_SER_IDLE) && regs[0x3B] == 3 && regs[0x34] == 3 && regs[0x35] == 0xD090 && regs[0x36] == 3 &&
          regs[0x3F] == 0x1B0D && !strcmp(row_value(UI_SER_BURST), "3"), "the burst: %04X%04X", regs[0x36], regs[0x35]);
    scope_ui_set_setting(UI_SER_EVENT, SCOPE_SE_PARITY);
    CHECK(!scope_ui_setting_enabled(UI_SER_VALUE) && !scope_ui_setting_enabled(UI_SER_QUAL) && !scope_ui_setting_enabled(UI_SER_BASE), "muted");
    frame();
    CHECK(!strcmp(drawn.trig_level, "No parity") && !strncmp(drawn.toast, "No parity set", 13), "'%s'", drawn.trig_level);
    l.baud = 20000000;
    scope_set_serial_line(&l);
    frame();
    CHECK(!strcmp(drawn.trig_level, "Too fast"), "'%s'", drawn.trig_level);
    CHECK(!strcmp(row_value(UI_TRIG_COUPLING), "no row") && scope_ui_setting(UI_TRIG_COUPLING) == SCOPE_TC_AC, "Coupling kept, not shown");
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_EDGE);
    frame();
    CHECK((regs[0x30] >> 8) != 0 && strcmp(drawn.trig_level, "Too fast"), "Edge again, AC");
    scope_set_coupling(SCOPE_TC_DC);
    static const struct scope_serial first = {SCOPE_SE_DATA, 0, 0, false, 0, SCOPE_SER_IDLE_US};
    CHECK(scope_set_serial(&first), "the defaults");
    ours = seg_core = uart_core = false;
    scope_init();
    scope_ui_init("test");
    frame();
}

// Trigger, Type I2C: offered only with the image that has it, refused with CH2 off; its rows, which are muted, what a host's
// masks look like and that a value set here drops them; the words in the top bar once CH2 is off
static void test_i2c_trigger(void) {
    clock_ms = now;
    ours = seg_core = uart_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_I2C);
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_EDGE, "an older image: none");
    i2c_core = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    bool ch2 = scope_i2c_both();
    CHECK(scope_set_display(2, false), "CH2 off");
    static const struct scope_serial_line line = {115200, 8, 0, false};
    scope_set_serial_line(&line);  // else UART's own warning takes the toast's place
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_I2C);  // Previous from Edge
    frame();
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_SERIAL && !strcmp(drawn.toast, "I2C needs CH2 on"), "toast '%s'", drawn.toast);
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_I2C);  // Next from UART
    CHECK(scope_ui_setting(UI_TRIG_KIND) == SCOPE_TK_EDGE, "past it, not stuck");
    CHECK(scope_set_display(2, true), "CH2 on");
    scope_ui_set_setting(UI_TRIG_KIND, SCOPE_TK_I2C);
    frame();
    CHECK(drawn.trig_kind == SCOPE_TK_I2C && (regs[0x30] & 0x74) == 0x70 && regs[0x3F] == 0x9900, "%04X %04X",
          regs[0x30], regs[0x3F]);
    CHECK(!strcmp(row_value(UI_I2C_EVENT), "Start") && !strcmp(row_value(UI_I2C_ADDR), "Any") && !strcmp(row_value(UI_I2C_DATA), "Any") &&
          !strcmp(row_value(UI_I2C_BYTE), "Any") && !strcmp(row_value(UI_I2C_SDA), "CH1") && !strcmp(row_value(UI_TRIG_COUPLING), "no row"), "at first");
    static const uint16_t rows[] = {UI_I2C_ADDR, UI_I2C_DIR, UI_I2C_ACK, UI_I2C_QUAL, UI_I2C_BYTE, UI_I2C_DATA};
    static const uint8_t live[] = {0, 0, 0, 7, 0x1F, 3};  // by event, a bit a row; Data's value muted under Any
    for (unsigned e = 0; e < 6; e++) {
        scope_ui_set_setting(UI_I2C_EVENT, (int32_t)e);
        for (unsigned i = 0; i < 6; i++) CHECK(scope_ui_setting_enabled(rows[i]) == (live[e] >> i & 1), "event %u row %u", e, i);
    }
    scope_ui_set_setting(UI_I2C_EVENT, SCOPE_IE_DATA);
    scope_ui_set_setting(UI_I2C_ADDR, 0x50);
    scope_ui_set_setting(UI_I2C_DIR, SCOPE_ID_READ);
    scope_ui_set_setting(UI_I2C_QUAL, 1 + SCOPE_SQ_GREATER);
    scope_ui_set_setting(UI_I2C_DATA, 0x34);
    scope_ui_set_setting(UI_I2C_BYTE, 2);
    scope_ui_set_setting(UI_I2C_ACK, SCOPE_IA_NACK);
    CHECK(regs[0x3F] == 0xDD34 && regs[0x37] == 0xFFA1 && regs[0x38] == 0xFF && regs[0x34] == 2 && regs[0x3B] == 2, "%04X %04X%04X %u %u",
          regs[0x3F], regs[0x38], regs[0x37], regs[0x34], regs[0x3B]);
    CHECK(!strcmp(row_value(UI_I2C_ADDR), "0x50") && !strcmp(row_value(UI_I2C_DATA), "0x34") && !strcmp(row_value(UI_I2C_BYTE), "2") &&
          scope_ui_setting_enabled(UI_I2C_DATA), "'%s'", row_value(UI_I2C_ADDR));
    struct scope_i2c v;
    scope_i2c(&v);
    v.addr_mask = 0x78, v.mask = 0xF0, v.value2 = 0x56, v.mask2 = 0xFF;
    CHECK(scope_set_i2c(&v) && !strcmp(row_value(UI_I2C_ADDR), "1010xxx"), "'%s'", row_value(UI_I2C_ADDR));
    CHECK(!strcmp(row_value(UI_I2C_DATA), "0011xxxx 56"), "'%s'", row_value(UI_I2C_DATA));
    scope_ui_set_setting(UI_I2C_DATA, 0x99);
    scope_ui_set_setting(UI_I2C_ADDR, UI_I2C_ADDR_ANY);
    scope_i2c(&v);
    CHECK(v.value == 0x99 && v.mask == 0xFF && !v.mask2 && !v.addr_mask && !strcmp(row_value(UI_I2C_ADDR), "Any"), "whole and alone");
    scope_ui_set_setting(UI_I2C_QUAL, 0);
    CHECK(!strcmp(row_value(UI_I2C_DATA), "Any") && !scope_ui_setting_enabled(UI_I2C_DATA), "any byte");
    scope_ui_set_setting(UI_I2C_SDA, 1);
    CHECK(sda == 2 && !strcmp(row_value(UI_I2C_SDA), "CH2"), "the decoder's SDA");
    sda = 1;
    CHECK(scope_set_display(2, false), "CH2 off");
    frame();
    CHECK(!strcmp(drawn.trig_level, "CH2 off") && !strncmp(drawn.toast, "CH2 is off", 10) && (regs[0x30] & 0x73) == 1, "'%s', '%s', %04X",
          drawn.trig_level, drawn.toast, regs[0x30]);
    CHECK(scope_set_display(2, true), "CH2 on");
    frame();
    CHECK(strcmp(drawn.trig_level, "CH2 off") && (regs[0x30] & 0x74) == 0x70, "again: '%s'", drawn.trig_level);
    static const struct scope_i2c first;
    CHECK(scope_set_i2c(&first) && scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_display(2, ch2), "back");
    ours = seg_core = uart_core = i2c_core = false;
    scope_init();
    scope_ui_init("test");
    frame();
}

// Review of c322ef60: a kind other than Edge at 100 ms/div takes triggered 8K records, which a read's restore (a full
// setup) restarts; the decoder's tick waits as the lease does, for a record begun after the last setup
static void test_decode_fresh(void) {
    clock_ms = now;
    ours = true;
    scope_init();
    scope_settled();
    scope_ui_init("test");
    struct scope_info si;
    scope_info(&si);
    unsigned tb = 0, tb0 = si.timebase;
    while (tb < scope_timebase_count() && strcmp(scope_timebase_name_of(tb), "100ms") != 0) tb++;
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE) && scope_set_timebase(tb), "Pulse at 100 ms/div");
    scope_set_sweep(SCOPE_SWEEP_AUTO);
    acq_status = 0x1D;  // done, ready, triggered
    for (int k = 0; k < 2000 && !scope_has_record(); k++) scope_poll();
    acq_status = 3;  // the next capture under way, not over the record (8K)
    scope_run(true);  // a full setup
    uint32_t fresh = scope_fresh_ms();
    CHECK(scope_has_record() && scope_busy_ms() == 0 && fresh > 2000, "a record, nothing busy, fresh %u ms",
          (unsigned)fresh);
    proto = DECODE_UART;
    decodes = 0;
    for (uint32_t t = 0; t + 1000 < fresh; t += 500, now += 500, clock_ms += 500) frame();
    CHECK(decodes == 0, "%u decodes before a record could be in", decodes);
    for (int k = 0; k < 4; k++, now += 500, clock_ms += 500) frame();
    CHECK(decodes > 0, "then %u decodes", decodes);
    proto = DECODE_OFF;
    acq_status = 0;
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_timebase(tb0), "Edge again");
    ours = false;
}

// Review of 3b7d0776, under our backend: a host changing the trigger kind while Lower's number editor is open left it
// on another row of the new kind's page. The rows follow once the editor closes, on the same setting where it stays.
static void test_trig_rows_editing(void) {
    ours = true;
    scope_init();
    scope_ui_init("test");
    CHECK(scope_set_trig_kind(SCOPE_TK_PULSE), "Pulse");
    frame();
    key(KEY_SYSTEM);
    key(KEY_DOWN);
    key(KEY_DOWN);
    key(KEY_RIGHT);  // Trigger: Type, Source, Polarity, Level, When, Lower
    for (int k = 0; k < 5; k++) key(KEY_DOWN);
    key(KEY_RIGHT);
    frame();
    const ui_item_t *it = ui_menu_item(drawn_menu);
    CHECK(drawn_menu->editing && it && it->id == UI_TRIG_TLOW, "Lower's editor open: row %s", it ? it->name : "-");
    CHECK(scope_set_trig_kind(SCOPE_TK_TIMEOUT), "a host's Timeout");
    frame();
    it = ui_menu_item(drawn_menu);
    CHECK(drawn_menu->editing && it && it->id == UI_TRIG_TLOW && !strcmp(it->name, "Lower"),
          "still Lower's editor under it: row %s", it ? it->name : "-");
    key(KEY_UP);
    key(KEY_F1);  // done: the lower time a step up
    frame();
    it = ui_menu_item(drawn_menu);
    CHECK(!drawn_menu->editing && it && it->id == UI_TRIG_TLOW && !strcmp(it->name, "Time"),
          "then Timeout's rows, on Time: row %s", it ? it->name : "-");
    key(KEY_BACK);
    key(KEY_BACK);
    CHECK(scope_set_trig_kind(SCOPE_TK_EDGE) && scope_set_trig_time(false, SCOPE_TRIG_LOW_NS), "back to Edge");
    frame();
    ours = false;
}

// The Trig key: rising, falling and, under our backend with a type that has it, either
static void test_trig_key(void) {
    static const enum scope_edge both[4] = {SCOPE_EDGE_FALL, SCOPE_EDGE_EITHER, SCOPE_EDGE_RISE, SCOPE_EDGE_FALL};
    static const enum scope_edge two[4] = {SCOPE_EDGE_FALL, SCOPE_EDGE_RISE, SCOPE_EDGE_FALL, SCOPE_EDGE_RISE};
    for (int k = 0; k < 4; k++) {  // stock's; our Edge, Runt, Pulse
        ours = k > 0;
        scope_init();
        scope_ui_init("test");
        static const enum scope_trig_kind kinds[4] = {SCOPE_TK_EDGE, SCOPE_TK_EDGE, SCOPE_TK_RUNT, SCOPE_TK_PULSE};
        CHECK(scope_set_trig_kind(kinds[k]) && scope_set_edge(SCOPE_EDGE_RISE), "kind %d", (int)kinds[k]);
        const enum scope_edge *want = k == 1 || k == 2 ? both : two;
        for (int i = 0; i < 4; i++) {
            struct scope_trigger t;
            key(KEY_TRIG);
            frame();
            scope_trigger(&t);
            CHECK(t.edge == want[i] && drawn.trig_edge == want[i], "case %d, press %d: edge %d", k, i + 1, (int)t.edge);
        }
        scope_set_edge(SCOPE_EDGE_RISE);
        scope_set_trig_kind(SCOPE_TK_EDGE);
    }
    ours = false;
}

static uint32_t uv1(void) {
    struct scope_channel c;
    scope_channel(1, &c);
    return c.uv;
}

// Channel > Fine: muted under stock's; under ours the V/div row steps and names it, F1 and the cursors follow, the level's
// marker sits where the trace is drawn, a host's CHAN1:CONT SCALE names a step, and a fixed reference is as it was seen
static void test_fine_vdiv(void) {
    ours = false;
    scope_init();
    CHECK(!scope_ui_setting_enabled(UI_CH1_FINE) && !scope_ui_setting_enabled(UI_CH2_FINE), "stock's: muted");
    ours = true;
    scope_init();
    scope_ui_init("test");
    scope_set_probe(1, 1);
    scope_set_range_ch(1, 6);
    CHECK(scope_ui_setting_enabled(UI_CH1_FINE), "ours has it");
    scope_ui_set_setting(UI_CH1_FINE, 1);
    CHECK(scope_ui_setting(UI_CH1_FINE) == 1 && scope_ui_setting(UI_CH2_FINE) == 0, "CH1's switch");
    key(KEY_SYSTEM), key(KEY_F1);  // Settings, Channel 1: its first row is V/div
    key(KEY_RIGHT), key(KEY_RIGHT);
    CHECK(uv1() == 1200000 && scope_ui_setting(UI_CH1_VDIV) == 6, "the row steps: %u uV", (unsigned)uv1());
    key(KEY_LEFT), key(KEY_LEFT), key(KEY_LEFT);
    CHECK(uv1() == 990000, "and back: %u uV", (unsigned)uv1());
    scope_set_vdiv_uv(1, 10500);
    key(KEY_LEFT), key(KEY_LEFT);  // the list's first name: Left there is its last
    CHECK(uv1() == 10000, "10.5 mV, Left twice: %u uV", (unsigned)uv1());
    key(KEY_BACK), key(KEY_BACK);
    scope_ui_set_setting(UI_CH1_VDIV, 7);  // the neighbour of the name shown, all the same a step
    CHECK(uv1() == 2000000, "a host's step: %u uV", (unsigned)uv1());

    CHECK(scope_set_vdiv_uv(1, 2100000) && scope_set_pos(1, 10), "2.1 V/div");
    scope_set_trigger_uv(4200000);  // 2 div over 0 V
    key(KEY_F1);
    frame();
    CHECK(strstr(drawn.key_value[0], "2.1V") && drawn.trig_y == 60 && drawn.ch[0].pos == 10, "F1 %s, the level's marker at %d",
          drawn.key_value[0], drawn.trig_y);
    sk_cursors_set(true);
    frame();
    CHECK(drawn.cursors && drawn.cur_v_per_count > 0.0839f && drawn.cur_v_per_count < 0.0841f, "a row is %g V", (double)drawn.cur_v_per_count);
    sk_cursors_set(false);

    // R1 taken at 2.1 V/div from the 5 V range at +10: fixed, magnified about its 0 V; following, by the volts
    struct ref_info i = {0, 1, 8, 0, 9, 10, 0, 0, (uint16_t)vdiv_code(true, 2100000)};
    int8_t pts[REF_POINTS] = {0};
    CHECK(refs_save(0, &i, pts) == REF_OK, "R1");
    float gain;
    int16_t from, to;
    refs_app_set_follow(0, false);
    refs_app_scale(0, &gain, &from, &to);
    CHECK(gain > 2.380f && gain < 2.382f && from == 10 && to == 10, "fixed: %g, %d to %d", (double)gain, from, to);
    refs_app_set_follow(0, true);
    scope_set_vdiv_uv(1, 4000000), scope_set_pos(1, -5);
    refs_app_scale(0, &gain, &from, &to);
    CHECK(gain == 1.25f && from == 10 && to == -5, "following at 4 V/div: %g, %d to %d", (double)gain, from, to);
    char text[32];
    refs_app_text(text, 0, REF_OK, true);
    CHECK(!strncmp(text, "Saved R1: CH1 2.1V ", 19), "%s", text);
    i.v_fine = (uint16_t)vdiv_code(true, 1100000);  // not of its range: as an older build's
    refs_save(0, &i, pts);
    refs_app_set_follow(0, false);
    refs_app_scale(0, &gain, &from, &to);
    CHECK(gain == 1 && from == 0 && to == 0, "another range's value isn't used");
    refs_app_show(0, false);
    scope_ui_set_setting(UI_CH1_FINE, 0);
    CHECK(uv1() == 5000000, "off at 4 V: %u uV", (unsigned)uv1());
    scope_set_pos(1, 0);
    scope_set_trigger_uv(0);
    scope_set_range_ch(1, 6);
    ours = false;
}

int main(void) {
    scope_init();
    scope_ui_init("test");
    frame();
    test_back_table();
    test_tag();
    test_list();
    test_narrow_address();
    test_cards_timer();
    test_cards_boxes();
    test_protocol_keys();
#ifdef BOARD_HDS242S_V12
    test_fft_view();
    test_xy_tester();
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
    test_fpga_install();
    test_span_record();
    test_refs_ours();
    test_decode_busy();
    test_decode_fresh();
    test_stop_toast();
    test_rate_shown();
    test_toast_free();
    test_segments();
    test_trigger_out();
    test_trig_rows_editing();
    test_trig_key();
    test_fine_vdiv();
    test_uart_trigger();  // with a menu opened by one before it
    test_i2c_trigger();
    CHECK(bands_differ == 0, "%u bands drew another view than their frame's first", bands_differ);
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
