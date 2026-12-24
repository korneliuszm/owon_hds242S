// power_ui.c with gen_ui.c: releasing the power key (held past the box's 250 ms) must only redraw the screen shown.
// On the generator screen it called gen_ui_enter(), which closed a number edit in progress (review C7).
#include <stdio.h>
#include <string.h>

#include "battery.h"
#include "gen.h"
#include "gen_ui.h"
#include "sysmenu.h"
#include "keys.h"
#include "lcd.h"
#include "meter_ui.h"
#include "modes.h"
#include "power_ui.h"
#include "powermgr.h"
#include "scope_ui.h"
#include "ui/gfx.h"
#include "uart_scpi.h"
#include "ui_time.h"
#include "board.h"
#include "usb.h"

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

// What the screens call, as stubs: the generator's state is a few variables; the frames sent are kept
static uint8_t sent[GFX_FRAME_BYTES];
static unsigned sent_at, frames;
static double freq = 1000;
static int freq_sets, scope_redraws, meter_redraws;
static enum app_mode mode = MODE_GEN;

void lcd_frame_begin(void) { sent_at = 0; }
void lcd_frame_rows(const uint8_t *rows, unsigned bytes) {
    if (sent_at + bytes <= sizeof sent) memcpy(sent + sent_at, rows, bytes);
    sent_at += bytes;
}
void lcd_frame_end(void) { frames++; }
uint8_t *lcd_frame(void) { return 0; }
void lcd_flush(void) {}
void modes_send_palette(uint16_t cd) { (void)cd; }
void ui_time_begin(int screen) { (void)screen; }
void ui_time_end(int screen) { (void)screen; }
// sysmenu.c: the System menu, never opened here
bool sysmenu_get(uint16_t id, int32_t *v) { (void)id, (void)v; return false; }
bool sysmenu_set(uint16_t id, int32_t v) { (void)id, (void)v; return false; }
bool sysmenu_action(uint16_t id) { (void)id; return false; }
bool sysmenu_msg_shown(void) { return false; }
bool sysmenu_msg_tick(void) { return false; }
uint32_t board_millis(void) { return 0; }
bool uart_scpi_host_recent(uint32_t now_ms) { (void)now_ms; return false; }
int sysmenu_msg_key(int key) { (void)key; return 0; }
void sysmenu_msg_draw(void) {}
bool usb_configured(void) { return false; }
int battery_percent(void) { return 80; }
bool battery_charging(void) { return false; }
bool powermgr_battery_low(void) { return false; }
enum app_mode modes_current(void) { return mode; }
void scope_ui_redraw(void) { scope_redraws++; }
void meter_ui_redraw(void) { meter_redraws++; }

bool gen_is_on(void) { return false; }
int gen_lent(void) { return 0; }
bool gen_present(void) { return true; }
static enum gen_shape shape = GEN_SINE;
static struct gentime times[2] = {{9000, GENTIME_MS}, {1000, GENTIME_MS}};
static int time_sets;
enum gen_shape gen_shape_now(void) { return shape; }
bool gen_set_time(bool high, struct gentime t) { return times[high] = t, time_sets++, true; }
struct gentime gen_time(bool high) { return times[high]; }
double gen_freq(void) { return freq; }
long gen_amplitude_mv(void) { return 1000; }
long gen_offset_mv(void) { return 0; }
int gen_duty(void) { return 50; }
int gen_symmetry(void) { return 50; }
bool gen_levels_fixed(void) { return false; }
double gen_freq_clamp(double hz) { return hz; }
bool gen_set_freq(double hz) {
    freq = hz;
    freq_sets++;
    return true;
}
bool gen_set_amplitude(long mv) { return (void)mv, true; }
bool gen_set_offset(long mv) { return (void)mv, true; }
bool gen_set_load(unsigned ohm) { return (void)ohm, true; }
bool gen_set_arb(int w) { return (void)w, true; }
int gen_arb(void) { return 0; }
bool gen_set_user(void) { return false; }  // no host table here (genuser.c linked, empty)
bool gen_user(void) { return false; }
double gen_out_freq(void) { return freq; }
bool gen_set_out_freq(double hz) { return gen_set_freq(hz); }
bool gen_set_srate(double sps) { return (void)sps, false; }
uint32_t gen_srate(void) { return 1024000; }
unsigned gen_load_ohm(void) { return 0; }
long gen_amp_max_mv(void) { return GEN_AMP_MAX_MV; }
long gen_offset_max_mv(void) { return GEN_OFFSET_MAX_MV; }
bool gen_set_duty(int d) { return (void)d, true; }
bool gen_set_symmetry(int s) { return (void)s, true; }
void gen_output(bool on) { (void)on; }
bool gen_load(enum gen_shape s, bool out) { return (void)s, (void)out, true; }

int main(void) {
    static uint8_t screen[GFX_FRAME_BYTES];
    uint32_t t = 10000;
    gen_ui_enter();
    gen_ui_key(KEY_F2, t);  // the frequency's number editor
    int before = freq_sets;
    gen_ui_key(KEY_UP, t);
    CHECK(freq_sets == before + 1, "the editor is open: Up changes the frequency");
    CHECK(gen_ui_poll(t) && frames == 1 && sent_at == GFX_FRAME_BYTES, "the generator screen is sent");
    memcpy(screen, sent, sizeof screen);

    // the power key held 0.5 s: the box shows (from 250 ms) over the screen, the release redraws without it
    power_ui_poll(false, t, 1000);  // key up: the hold's clock starts at the press
    CHECK(!power_ui_poll(true, t, 1000), "the hold is not complete");
    t += 500;
    CHECK(!power_ui_poll(true, t, 1000) && power_ui_shown(), "the box is up");
    CHECK(frames == 2 && memcmp(sent, screen, sizeof sent), "the box is sent over the screen");
    t += 20;
    CHECK(!power_ui_poll(false, t, 1000) && !power_ui_shown(), "released: the box is gone");
    CHECK(scope_redraws == 0 && meter_redraws == 0, "only the generator screen redraws");
    t += 100;
    CHECK(gen_ui_poll(t) && !memcmp(sent, screen, sizeof sent), "the next frame is the screen alone");

    before = freq_sets;
    gen_ui_key(KEY_UP, t);
    CHECK(freq_sets == before + 1, "the edit is still open after the release (Up changed the frequency, did not move a row)");

    // The timed pulse: F2 and F3 edit its high and low time. Nothing changes before Apply, F2 there is the unit, and Back
    // leaves the time as it was
    gen_ui_key(KEY_BACK, t);
    shape = GEN_TIMED;
    gen_ui_enter();
    gen_ui_key(KEY_F2, t);  // 1 ms
    gen_ui_key(KEY_LEFT, t);
    gen_ui_key(KEY_UP, t);  // the units digit
    gen_ui_key(KEY_F2, t);
    CHECK(time_sets == 0, "no value on the way is played");
    gen_ui_key(KEY_F1, t);
    CHECK(time_sets == 1 && times[1].milli == 2000 && times[1].unit == GENTIME_S, "2 s: %u of unit %u", times[1].milli, times[1].unit);
    gen_ui_key(KEY_F3, t);
    gen_ui_key(KEY_UP, t);
    gen_ui_key(KEY_BACK, t);
    CHECK(time_sets == 1 && times[0].milli == 9000 && times[0].unit == GENTIME_MS, "Back: the low time kept");
    times[0] = (struct gentime){1, GENTIME_S};
    gen_ui_key(KEY_F3, t);
    gen_ui_key(KEY_F2, t);  // s to us: 0.001 us isn't played, the least is 1 us
    gen_ui_key(KEY_F1, t);
    CHECK(time_sets == 2 && times[0].milli == 1000 && times[0].unit == GENTIME_US, "held at 1 us");
    shape = GEN_SINE;
    gen_ui_enter();

    // the other screens still just redraw
    mode = MODE_SCOPE;
    CHECK(!power_ui_poll(true, t, 1000), "scope: pressed");
    t += 500;
    CHECK(!power_ui_poll(true, t, 1000), "scope: held");
    t += 20;
    power_ui_poll(false, t, 1000);
    CHECK(scope_redraws == 1 && meter_redraws == 0, "scope: one redraw");
    mode = MODE_METER;
    CHECK(!power_ui_poll(true, t + 100, 1000), "meter: pressed");
    t += 600;
    CHECK(!power_ui_poll(true, t, 1000), "meter: held");
    t += 20;
    power_ui_poll(false, t, 1000);
    CHECK(meter_redraws == 1, "meter: one redraw");

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
