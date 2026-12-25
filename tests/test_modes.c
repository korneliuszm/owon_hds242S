// modes.c on the real scope.c and our backend (scope_hw_fh.c) with a fake ACQ_STATUS, its other neighbours stubbed:
// leaving the scope screen during a Stop that waits for a 64K capture stops it, and the scope comes back stopped,
// by the Mode key and by SCPI's mode change alike (review of 316c12f7).
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "autoset.h"
#include "decode_scpi.h"
#include "gen.h"
#include "gen_ui.h"
#include "keys.h"
#include "lcd.h"
#include "logs_app.h"
#include "meter.h"
#include "meter_ui.h"
#include "modes.h"
#include "powermgr.h"
#include "res.h"
#include "scheme.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_ui.h"
#include "selfcal.h"
#include "shots.h"
#include "sysmenu.h"
#include "ui/meter_screen.h"
#include "wake.h"

uint8_t rec_image[0x674];  // zeroed: scope.c's fallbacks
static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

// Our gateware's IDs and map; ACQ_STATUS as the test sets it (test_scope_hw.c's fake)
static uint32_t clock_ms;
static uint16_t acq_status;
uint32_t board_millis(void) { return clock_ms++; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }
void fpga_write(uint8_t r, uint16_t v) { (void)r, (void)v; }
uint16_t fpga_read(uint8_t r) {
    return r == 0x00 ? 0x4648 : r == 0x04 ? 0x4453 : r == 0x49 || r == 0x05 ? 1 : r == 0x1A ? acq_status : 0;
}
void board_run_led_init(bool running) { (void)running; }
void board_run_led(bool running) { (void)running; }

// The neighbours modes.c calls: nothing of theirs matters here
static unsigned resumes;
void scope_ui_init(const char *version) { (void)version, resumes++; }
bool scope_ui_poll(uint32_t now) { return (void)now, false; }
void scope_ui_key(int key, uint32_t now) { (void)key, (void)now; }
void scope_ui_hold(int key, uint32_t now) { (void)key, (void)now; }
void scope_ui_repeat(int key, unsigned n, uint32_t now) { (void)key, (void)n, (void)now; }
void scope_ui_toast(const char *text, uint32_t now) { (void)text, (void)now; }
bool scope_ui_toast_free(uint32_t now) { return (void)now, true; }
uint32_t scope_ui_state(void) { return 0; }
uint16_t scope_ui_palette_cd(void) { return 0; }
bool scope_ui_single_save_due(uint32_t now, uint32_t *since) { return (void)now, (void)since, false; }
void scope_ui_single_save_clear(void) {}
void autoset_cancel(void) {}
void selfcal_cancel(void) {}
#ifdef BOARD_HDS242S_V12
void xy_app_cancel(void) {}  // xy_app.c: the component tester given back when the scope screen is left
#endif
void meter_init(bool on) { (void)on; }
void meter_poll(void) {}
void meter_suspend(void) {}
void meter_resume(void) {}
void meter_stats(struct meter_stats *s) { memset(s, 0, sizeof *s); }
static bool buffer_free = true;
static struct meter_trend *lent;
void meter_ui_enter(uint32_t now) { (void)now, lent = NULL; }
void meter_ui_lend(struct meter_trend *t) { lent = t; }
bool res_record_may_read(void) { return buffer_free; }
void meter_ui_tick(uint32_t now) { (void)now; }
bool meter_ui_poll(uint32_t now) { return (void)now, false; }
void meter_ui_key(int key, uint32_t now) { (void)key, (void)now; }
void meter_ui_hold(int key, uint32_t now) { (void)key, (void)now; }
void meter_ui_repeat(int key) { (void)key; }
void meter_ui_toast(const char *text, uint32_t now) { (void)text, (void)now; }
bool meter_ui_toast_free(uint32_t now) { return (void)now, true; }
uint32_t meter_ui_state(void) { return 0; }
void gen_ui_enter(void) {}
bool gen_present(void) { return true; }
bool gen_is_on(void) { return false; }
bool powermgr_battery_low(void) { return false; }
int powermgr_wake(void) { return 0; }
void powermgr_activity(uint32_t now) { (void)now; }
void sysmenu_msg_close(void) {}
void lcd_palette(const uint16_t *rgb565, int n) { (void)rgb565, (void)n; }
uint16_t scheme_palette[13];
void decode_scpi_gate(bool (*allowed)(void)) { (void)allowed; }
void gen_ui_key(int key, uint32_t now) { (void)key, (void)now; }
void gen_ui_repeat(int key, uint32_t now) { (void)key, (void)now; }
bool gen_ui_poll(uint32_t now) { return (void)now, false; }
void gen_ui_toast(const char *text, uint32_t now) { (void)text, (void)now; }
bool gen_ui_toast_free(uint32_t now) { return (void)now, true; }
uint32_t gen_ui_state(void) { return 0; }
void logs_app_saved(bool scope, uint32_t now) { (void)scope, (void)now; }
void meter_session(struct meter_session *s) { memset(s, 0, sizeof *s); }
bool meter_busy(void) { return false; }
void meter_ui_led(bool *hold, bool *warn, uint32_t *reading_ms) { *hold = *warn = false, *reading_ms = 0; }
bool res_save_may_start(void) { return true; }
bool res_decode_may_run(void) { return true; }
bool shots_request(const char *screen, uint32_t now_ms) { return (void)screen, (void)now_ms, false; }
bool shots_take_message(char *buf, size_t cap) { return (void)buf, (void)cap, false; }
int ui_meter_permille(float value, const char *range_label) { return (void)value, (void)range_label, 0; }
bool wake_meter_moved(struct wake_meter *w, unsigned func, const char *range, bool rel, int permille, bool usable) {
    return (void)w, (void)func, (void)range, (void)rel, (void)permille, (void)usable, false;
}

static void run_poll(unsigned n) {
    for (unsigned k = 0; k < n; k++) scope_poll();
}

static bool running(void) {
    struct scope_info i;
    scope_info(&i);
    return i.running;
}

// A 64K capture at 10 ms/div under way, a Stop waiting for it
static void stop_waiting(void) {
    scope_run(true);
    acq_status = 3;
    run_poll(1);
    scope_run(false);
    struct scope_info i;
    scope_info(&i);
    CHECK(i.running && i.stopping);
}

void au_cancel(void) {}  // autouart_app.c: modes.c ends a scan on a mode change

int main(void) {
    scope_init();
    CHECK(scope_hw == &scope_hw_fh);
    scope_settled();
    modes_init(MODE_SCOPE, "test");
    unsigned tb = 0;
    while (tb < scope_timebase_count() && strcmp(scope_timebase_name_of(tb), "100ms") != 0) tb++;
    scope_set_display(2, false);
    CHECK(scope_set_roll(SCOPE_ROLL_OFF) && scope_set_timebase(tb) && scope_depth() == 65536);
    scope_set_sweep(SCOPE_SWEEP_SINGLE);  // all the ring: a capture over the shown record
    acq_status = 3;
    for (int k = 0; k < 2000 && !scope_busy_ms(); k++) scope_poll();  // the attenuators settle (a ms a clock read)
    CHECK(scope_busy_ms() > 1000);
    // the Mode key: to the meter and back
    stop_waiting();
    modes_key_release(KEY_MODE, 0, clock_ms);
    CHECK(modes_current() == MODE_METER && !running());
    modes_key_release(KEY_MODE, 0, clock_ms);
    CHECK(modes_current() == MODE_SCOPE && !running() && resumes == 2);
    // SCPI's :MODe (modes_set): the same
    stop_waiting();
    CHECK(modes_set(MODE_GEN, clock_ms) && !running());
    CHECK(modes_set(MODE_SCOPE, clock_ms) && !running());
    // running without a Stop: comes back running
    scope_run(true);
    CHECK(modes_set(MODE_METER, clock_ms) && !running());
    CHECK(modes_set(MODE_SCOPE, clock_ms) && running());
    // The meter's trend gets its place in the record buffer only once no reply or save is read out of it
    buffer_free = false;
    CHECK(modes_set(MODE_METER, clock_ms));
    modes_poll(clock_ms);
    CHECK(!lent);
    buffer_free = true;
    CHECK(!lent);
    modes_poll(clock_ms);
    CHECK(lent);
    buffer_free = false;  // a short reply on the meter screen ends below it
    modes_poll(clock_ms);
    CHECK(lent);
    CHECK(modes_set(MODE_SCOPE, clock_ms) && !lent);  // and back: the scope's again
    CHECK(modes_set(MODE_METER, clock_ms) && modes_set(MODE_GEN, clock_ms));  // left before it was free
    buffer_free = true;
    modes_poll(clock_ms);
    CHECK(!lent);
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
