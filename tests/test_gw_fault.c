// The fault recovery (gwfault.c, gwfault_hw.c) over scope.c, gen.c and our gateware's Verilated core (gw_model.h): the
// PLL's lock dropped while the scope runs and the generator plays, our reset by command, the lock shut, a stopped
// scope; each time the registers as before, the generator off at 0 V, records again. Then the bounds: a single bad
// reading, recoveries in a row, no answer, another gateware. The panel, meter and screens are stubbed.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "autoset.h"
#include "gen.h"
#include "gw_memo.h"
#include "gw_model.h"
#include "gwfault.h"
#include "gwfault_hw.h"
#include "lcd.h"
#include "meter.h"
#include "modes.h"
#include "powermgr.h"
#include "refs_app.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"
#include "scope_ui.h"
#include "scpi.h"
#include "selfcal.h"
#include "synth_record.h"
#include "zoyi_scpi.h"

uint8_t rec_image[0x674];
static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static enum { BUS_OK, BUS_DEAD, BUS_OTHER } bus;
static unsigned bad_reads, writes;
static uint32_t ms_ahead;
static int zero_reads = -1;  // 57 reads this, as an image without it would; -1 as it is
static unsigned zero_logs;

uint16_t fpga_read(uint8_t index) {
    uint16_t v = gw_read(index);
    if (bus == BUS_DEAD) return 0xFFFF;
    if (bus == BUS_OTHER) return index == 0x49;  // ready, as stock's is, without our IDs
    if (bad_reads) return bad_reads--, v ^ 0x0100U;
    if (index == 0x57 && zero_reads >= 0) return (uint16_t)zero_reads;
    return v;
}
void fpga_write(uint8_t index, uint16_t value) {
    writes++;
    gw_write(index, value);
}
uint32_t board_millis(void) { return gw_millis() + ms_ahead; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) {
    zero_logs += strstr(fmt, "doesn't hold our 0 V") != NULL;
    if (!getenv("GW_DEBUG") && !strstr(fmt, "fault")) return;
    va_list ap;
    va_start(ap, fmt);
    printf("  log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

// ---- the other modules: what the recovery asks of them ----

static unsigned n_lcd, n_cancel, n_layer;
static bool lost_in_lcd;  // the clock goes again while the panel is set up, for all of scope_restore
static char toast[64], message[160];
void autoset_cancel(void) { n_cancel++; }
void selfcal_cancel(void) { n_cancel++; }
void zoyi_scpi_release(void) { n_cancel++; }
void lcd_init(void) {
    n_lcd++;
    fpga_write(0xAD, 0);
    if (lost_in_lcd) bus = BUS_DEAD;
}
uint16_t modes_palette_cd(void) { return 0x1234; }
void modes_send_palette(uint16_t cd) { fpga_write(0xCD, cd); }
void powermgr_light_again(void) { fpga_write(0xAD, 500); }
void refs_app_layer_forget(void) { n_layer++; }
void meter_gateware_again(void) { fpga_write(0xAA, 3); }
void modes_toast(const char *text, uint32_t now) { (void)now, snprintf(toast, sizeof toast, "%s", text); }
bool modes_set(enum app_mode m, uint32_t now) { return (void)now, m == MODE_SCOPE; }
void scope_ui_msg(const char *title, const char *text, const ui_key_t *keys) {
    (void)title, (void)keys;
    snprintf(message, sizeof message, "%s", text);
}

// ---- the signal and the main loop ----

static int8_t sample_at(int k, double t) {
    (void)k;
    return (int8_t)lround(50 * sin(2 * M_PI * fmod(t, 5000) / 5000));
}

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    static struct gw_memo memo;
    (void)user;
    s->a_rise = s->a_fall = s->b_rise = s->b_fall =
        (uint8_t)gw_memo_at(&memo, 5000, 50, 0, 0, sample_at, 0, (double)clock);
}

static void pass(void) {
    gwfault_poll(board_millis());
    scope_poll();
    gw_run_us(5);  // the model's time: a pass that reads nothing (the scope down) takes some too
}
static void run_ms(unsigned ms) {
    uint64_t end = gw_time_ns() + (uint64_t)ms * gw_ms_ns();
    while (gw_time_ns() < end) pass();
}

// The scope's captures take their own time, whatever the MCU's milliseconds: passes until a record is in, 20 ms at most
static bool recorded(void) {
    uint64_t end = gw_time_ns() + 20000000U;
    while (!scope_has_record() && gw_time_ns() < end) pass();
    return scope_has_record();
}

static struct gwfault_info info(void) {
    struct gwfault_info i;
    gwfault_info(&i);
    return i;
}

static const char *run(const char *line, int *err) {
    static char buf[256], text[128];
    scpi_out_t out = {.buf = buf, .cap = sizeof buf - 1};
    snprintf(text, sizeof text, "%s", line);
    size_t n = scpi_execute(text, strlen(text), &out) ? out.len : 0;
    while (n && buf[n - 1] == '\n') n--;
    buf[n] = '\0';
    *err = scpi_error_pop();
    while (scpi_error_pop()) {
    }
    return buf;
}

// What the firmware set, as the gateware reads it back: the lock, the acquisition, trigger, ADC clock and front end
static const uint8_t kept[] = {0x08, 0x0C, 0x0D, 0x11, 0x12, 0x13, 0x30, 0x31, 0x32, 0x39, 0x3A, 0x50, 0x53, 0x54, 0x57,
                               0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0xAA, 0xAD};
static void regs_now(uint16_t *v) {
    for (unsigned i = 0; i < sizeof kept; i++) v[i] = fpga_read(kept[i]);
}
static void same_regs(const uint16_t *was) {
    uint16_t now[sizeof kept];
    regs_now(now);
    for (unsigned i = 0; i < sizeof kept; i++) {
        if (now[i] != was[i]) printf("  register %02X: %04X, was %04X\n", kept[i], now[i], was[i]);
        CHECK(now[i] == was[i]);
    }
}

static bool gen_rests(void) {
    struct gw_pins p;
    gw_run_clocks(16);
    gw_get_pins(&p);
    return !gen_is_on() && fpga_read(0x90) == 0 && p.gen_off && p.dac == 0x2000 && fpga_read(0x56) == SYNTH_GEN_0V;
}

static void boot(void) {
    sc.ch1.range = 5, sc.ch1.uv = 500000, sc.ch2.range = 4, sc.ch2.uv = 200000;  // CH1's attenuator on
    scope_init();
    gen_set_group(scope_gen_group());
    gen_init();
    scope_settled();
    fpga_write(0xAA, 3), fpga_write(0xAD, 500);
    gwfault_hw_init();
}

static void faults(void) {
    uint16_t was[sizeof kept];
    unsigned info0;
    run_ms(230);  // the attenuator's 100 ms rest, and 100 ms more to settle
    CHECK(recorded());
    CHECK(fpga_read(0x57) == SYNTH_GEN_0V);
    CHECK(gen_rests());
    CHECK(gen_shape(GEN_SINE) && gen_is_on());
    regs_now(was);
    CHECK(fpga_read(0x60) == 1 && fpga_read(0x08) == 3);

    bad_reads = 1;  // one wrong answer: nothing happens
    run_ms(22);
    CHECK(info().phase == GWFAULT_OK && info().recovered == 0 && n_lcd == 0 && gen_is_on());

    puts("the PLL's lock dropped for 1 ms");
    gw_drop_lock(125000);
    gw_run_us(200);
    struct gw_pins p;
    gw_get_pins(&p);
    CHECK(p.gen_off && p.dac == 0x2000 && p.fe_att == 1);  // by the gateware itself; the attenuator's line stands
    run_ms(8);
    CHECK(fpga_read(0x56) == SYNTH_GEN_0V);  // 0 V with this unit's code, before any recovery
    uint64_t t0 = gw_time_ns();
    while (info().recovered == 0 && gw_time_ns() - t0 < 100ULL * gw_ms_ns()) pass();
    printf("recovered %lu ms after it, toast '%s'\n", (unsigned long)((gw_time_ns() - t0) / gw_ms_ns() + 8), toast);
    CHECK(info().phase == GWFAULT_OK && info().recovered == 1 && n_lcd == 1 && n_cancel == 3 && n_layer == 1);
    CHECK(strstr(toast, "output turned off") && gen_rests());
    same_regs(was);
    CHECK(fpga_read(0xCD) == 0x1234 || n_lcd == 1);
    run_ms(20);
    CHECK(recorded() && info().recovered == 1);
    gen_output(true);  // a key later: the whole generator again, its table too
    CHECK(gen_is_on() && fpga_read(0x90) == 1);
    unsigned moved = 0;
    for (int i = 0; i < 64; i++) {
        gw_run_us(13);
        gw_get_pins(&p);
        moved += p.dac != 0x2000;
    }
    CHECK(moved > 50);

    puts("lost again while the panel is set up");
    ms_ahead += GWFAULT_CALM_MS;
    lost_in_lcd = true;
    toast[0] = 0;
    gw_drop_lock(1000);
    unsigned lcd = n_lcd;
    for (int i = 0; i < 20000 && n_lcd == lcd; i++) pass();
    CHECK(n_lcd == lcd + 1 && bus == BUS_DEAD && toast[0] == 0);  // nothing is set up, so nothing is said
    CHECK(scope_fpga() != SCOPE_FPGA_OK && !gen_is_on());
    run_ms(32);
    CHECK(info().phase == GWFAULT_DOWN);
    lost_in_lcd = false;
    bus = BUS_OK;
    gw_drop_lock(1000);
    run_ms(40);
    CHECK(info().phase == GWFAULT_OK && strstr(toast, "output turned off") && scope_fpga() == SCOPE_FPGA_OK);
    same_regs(was);
    info0 = info().recovered;

    puts("RESet by command, the scope stopped");
    scope_run(false);
    run_ms(1);
    int e;
    run(":DEBug:GATEware:FAULt RESet", &e);
    CHECK(e == 0);
    run_ms(40);
    struct scope_info si;
    scope_info(&si);
    CHECK(info().recovered == info0 + 1 && si.state == SCOPE_STOP && !si.running && !scope_has_record());
    CHECK(strncmp(run(":DEBug:GATEware:FAULt?", &e), "ok,", 3) == 0);
    CHECK(fpga_read(0x0D) == 0x1E && gen_rests());

    puts("the lock shut, a Single waiting");
    scope_set_sweep(SCOPE_SWEEP_SINGLE);
    ms_ahead += GWFAULT_CALM_MS;  // the two before don't count any more
    run(":DEBug:GATEware:FAULt LOCK", &e);
    CHECK(e == 0);
    run_ms(40);
    CHECK(recorded());
    run_ms(1);
    scope_info(&si);
    CHECK(info().recovered == info0 + 2 && info().phase == GWFAULT_OK && si.state == SCOPE_STOP && scope_has_record());
    run(":DEBug:GATEware:FAULt nonsense", &e);
    CHECK(e != 0);
    scope_set_sweep(SCOPE_SWEEP_AUTO);

    puts("an image without GEN_ZERO, and the reset refused while locked");
    CHECK(zero_logs == 0);
    zero_reads = 0;
    gen_recover();
    CHECK(zero_logs == 1);
    zero_reads = -1;
    fpga_write(0x0C, 0);
    fpga_write(0x09, 0x1234);
    uint16_t features = fpga_read(0x0F);
    run(":DEBug:GATEware:FAULt RESet", &e);
    CHECK(e != 0 && fpga_read(0x09) == 0x1234);
    fpga_write(0x0E, 0xFA17);  // the gateware's own guard
    gw_run_us(1);
    CHECK(fpga_read(0x09) == 0x1234 && features && fpga_read(0x0F) == features);
    run_ms(40);
    CHECK(info().phase == GWFAULT_OK && info().recovered == info0 + 3);
}

static void bounds(void) {
    int e;
    puts("recoveries in a row");
    unsigned n0 = info().recovered;
    ms_ahead += GWFAULT_CALM_MS;
    for (unsigned k = 1; k <= GWFAULT_TRIES; k++) {
        run(":DEBug:GATEware:FAULt RESet", &e);
        run_ms(32);
        CHECK(info().phase == GWFAULT_OK && info().recovered == n0 + k);
    }
    CHECK(message[0] == 0);
    gen_output(true);
    CHECK(gen_is_on());
    run(":DEBug:GATEware:FAULt RESet", &e);
    run_ms(32);
    CHECK(info().phase == GWFAULT_FAILED && strstr(message, "Switch off and on"));
    CHECK(!gen_is_on());  // given up: no recovery turns it off, yet auto power-off and the screen go by it
    CHECK(fpga_read(0x0C) == 0 && fpga_read(0x0D) == 0);  // left locked
    CHECK(strncmp(run(":DEBug:GATEware:FAULt?", &e), "failed,", 7) == 0);
    run(":DEBug:GATEware:FAULt LOCK", &e);
    CHECK(e != 0);
    unsigned w = writes;
    scope_set_range_ch(1, 3), scope_set_timebase(12), scope_run(true);
    run_ms(32);
    CHECK(writes == w && info().phase == GWFAULT_FAILED);  // nothing more to the FPGA, no new try

    puts("no answer, then another gateware");
    boot();
    run_ms(12);
    message[0] = 0;
    bus = BUS_DEAD;
    run_ms(32);
    CHECK(info().phase == GWFAULT_DOWN);
    ms_ahead += GWFAULT_WAIT_MS;
    run_ms(32);
    CHECK(info().phase == GWFAULT_FAILED && message[0] == 0);  // no screen to show it on
    bus = BUS_OTHER;
    run_ms(32);
    CHECK(info().phase == GWFAULT_FAILED && strstr(message, "another\ngateware"));
    bus = BUS_OK;
}

int main(void) {
    synth_record(rec_image, sizeof rec_image);
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    gw_adc_source(adc, NULL);
    gwfault_scpi_register();
    boot();
    CHECK(scope_hw == &scope_hw_fh);
    faults();
    bounds();
    CHECK(gw_bus_errors() == 0);
    printf("%lu ms of scope time\n", (unsigned long)gw_millis());
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
