// meter.c, included by the test, on a model of U15: 0x06 autorange, 0x03 from autorange to manual in the same range, then
// the next range, round after the last (as stock's key and :DMM:RANGE count on). Range steps up and down, their ends,
// presses during a step, a range U15 lacks, an ignored byte. "Down" can only be done by going round.
#define GD32F303_H  // the real registers header stays out: plain memory instead
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t mem[256];
static uint32_t *reg_at(uint32_t a) { return &mem[(a >> 2) & 255U]; }
#define REG32(a) (*reg_at(a))
enum { USART1_IRQn = 38 };
#define USART1 0x100U
#define USART_STAT0(u) REG32((u) + 0x00U)
#define USART_DATA(u) REG32((u) + 0x04U)
#define USART_STAT0_TBE (1U << 7)
#define USART_STAT0_RBNE (1U << 5)
#define USART_STAT0_ORERR (1U << 3)
#define USART_STAT0_NERR (1U << 2)
#define USART_STAT0_FERR (1U << 1)
#define GPIOA 0x200U
#define GPIOB 0x240U
#define GPIOD 0x280U
#define GPIO_ISTAT(port) REG32((port) + 0x08U)
#define GPIO_BOP(port) REG32((port) + 0x10U)
#define GPIO_BC(port) REG32((port) + 0x14U)
enum { GPIO_PIN_2 = 1 << 2, GPIO_PIN_3 = 1 << 3, GPIO_PIN_5 = 1 << 5, GPIO_PIN_6 = 1 << 6, GPIO_PIN_7 = 1 << 7, GPIO_PIN_8 = 1 << 8 };
#define RCU_APB1EN REG32(0x300U)
#define RCU_APB2EN REG32(0x304U)
#define RCU_APB2_PA 1U
#define RCU_APB2_PB 2U
#define RCU_APB2_PD 4U
#define RCU_APB1_USART1 1U
#define FWDGT_CTL REG32(0x308U)
#define FWDGT_KEY_RELOAD 0xAAAAU
static uint32_t __get_PRIMASK(void) { return 0; }
static void __set_PRIMASK(uint32_t v) { (void)v; }
static void __disable_irq(void) {}
static void NVIC_SetPriority(int n, uint32_t p) { (void)n, (void)p; }
static void NVIC_EnableIRQ(int n) { (void)n; }
static void NVIC_DisableIRQ(int n) { (void)n; }

#include "../src/meter.c"

static int fails, checks;
#define CHECK(c)                                                \
    do {                                                        \
        checks++;                                               \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static uint32_t now = 1000;
uint32_t board_millis(void) { return now; }
void fpga_write(uint8_t r, uint16_t v) { (void)r, (void)v; }
uint16_t fpga_read(uint8_t r) { return (void)r, 0; }
void log_printf(const char *fmt, ...) { (void)fmt; }
void beep_play(const uint16_t *s, unsigned n, uint32_t t) { (void)s, (void)n, (void)t; }
void beep_stop(void) {}
void gpio_config(uint32_t p, uint32_t pins, uint32_t m) { (void)p, (void)pins, (void)m; }
void usart_init(uint32_t u, uint32_t b) { (void)u, (void)b; }

// U15: function nibble and sub-mode, its manual ranges LO to HI, the range autorange picks for the signal
static struct {
    uint8_t fn, lo, hi, range, natural;
    bool automatic;
    int ignore;       // bytes it will not take
    int steps, autos;  // 0x03 and 0x06 seen
    int starts;        // 0xEE seen
} u15;

static void u15_byte(uint8_t b) {
    if (b == CMD_RANGE) u15.steps++;
    if (b == CMD_AUTO) u15.autos++;
    if (b == CMD_START) u15.starts++;
    if (u15.ignore) {
        u15.ignore--;
        return;
    }
    if (b == CMD_AUTO) u15.automatic = true, u15.range = u15.natural;
    if (b != CMD_RANGE) return;
    if (u15.automatic) u15.automatic = false;
    else u15.range = u15.range >= u15.hi ? u15.lo : (uint8_t)(u15.range + 1);
}

static void u15_frame(void) {
    memset(rx_buf, 0, sizeof rx_buf);
    rx_buf[0] = (uint8_t)(u15.fn << 4 | u15.range);
    rx_buf[2] = 100;
    rx_buf[4] = 0x01;                              // DC
    rx_buf[5] = u15.automatic ? 0x20 : 0x00;
    rx_buf[7] = 0xAA, rx_buf[8] = 0x55;
    publish();
}

#define NO_BYTE 0xFFFFU
static void pass(uint32_t ms) {  // the main loop, a frame every 33 ms
    for (uint32_t i = 0; i < ms; i++) {
        now++;
        if (now % 33U == 0) u15_frame();
        USART_DATA(USART1) = NO_BYTE;
        meter_poll();
        if (USART_DATA(USART1) != NO_BYTE) u15_byte((uint8_t)USART_DATA(USART1));
    }
}

static uint32_t until_idle(void) {
    uint32_t t = now;
    while (meter_busy() && now - t < 20000U) pass(1);
    return now - t;
}

static void start(enum meter_func f, uint8_t lo, uint8_t hi, uint8_t range, bool automatic) {
    memset(&u15, 0, sizeof u15);
    u15.fn = meterfmt_func_fn(f), u15.lo = lo, u15.hi = hi, u15.range = u15.natural = range, u15.automatic = automatic;
    CHECK(meter_select(f, false));
    until_idle();
    pass(1000);
    CHECK(!meter_failed());
    u15.steps = u15.autos = 0;
}

static const char *label;
static uint32_t nudge(bool up, uint8_t want) {  // one press, followed to its end
    CHECK(meter_range_nudge(up, &label) == METER_NUDGE_SENT);
    CHECK(label && !strcmp(label, meterfmt_range_label(meter_target(), want)));
    uint32_t t = until_idle();
    CHECK(!meter_failed() && u15.range == want && !u15.automatic);
    pass(1000);  // and it stays there
    CHECK(u15.range == want && !u15.automatic);
    return t;
}

// Left before EE went out: U15 off with the lines in volts, so coming back starts it afresh, EE included
static void test_left_while_starting(enum meter_func f) {
    memset(&u15, 0, sizeof u15);
    u15.fn = meterfmt_func_fn(f), u15.automatic = true;
    meter_init(true);
    if (f != METER_DCV) CHECK(meter_select(f, false));
    pass(100);
    CHECK(state == ST_STARTING && !u15.starts);
    meter_suspend();
    CHECK(!(aa & 1U) && cur_pattern == PAT_V && !u15.starts);
    pass(100);
    meter_resume();
    CHECK(state == ST_STARTING && (aa & 1U) && meter_target() == f);
    until_idle();
    CHECK(u15.starts == 1 && !meter_failed());
    // Left once it runs: U15 stays on, and coming back sends no second EE
    pass(1000);
    meter_suspend();
    CHECK((aa & 1U) && cur_pattern == PAT_V);
    pass(100);
    meter_resume();
    until_idle();
    CHECK(u15.starts == 1 && !meter_failed());
}

int main(void) {
    USART_STAT0(USART1) = USART_STAT0_TBE;
    test_left_while_starting(METER_DCV);
    test_left_while_starting(METER_OHM);
    memset(&u15, 0, sizeof u15);
    meter_init(true);
    u15.fn = 0x3, u15.lo = 1, u15.hi = 4, u15.range = u15.natural = 2, u15.automatic = true;
    CHECK(meter_range_nudge(true, &label) == METER_NUDGE_BUSY && !label);  // U15 not up yet
    pass(3000);

    // Volts: every range, from manual and from autorange, both ways; never 0x06, never past an end
    for (int automatic = 0; automatic < 2; automatic++) {
        for (uint8_t r = 1; r <= 4; r++) {
            if (r < 4) {
                start(METER_DCV, 1, 4, r, automatic);
                CHECK(nudge(true, r + 1) < 2000);
                CHECK(u15.steps == 1 + automatic && u15.autos == 0);
            }
            if (r > 1) {
                start(METER_DCV, 1, 4, r, automatic);
                CHECK(nudge(false, r - 1) < 3000);
                CHECK(u15.steps == 3 + automatic && u15.autos == 0);
            }
        }
        start(METER_DCV, 1, 4, 4, automatic);
        CHECK(meter_range_nudge(true, &label) == METER_NUDGE_END && !label && !meter_busy() && u15.steps == 0);
        start(METER_DCV, 1, 4, 1, automatic);
        CHECK(meter_range_nudge(false, &label) == METER_NUDGE_END && !meter_busy() && u15.steps == 0);
    }

    // Ohms: the longest way round
    start(METER_OHM, 0, 6, 3, true);
    uint32_t t = nudge(false, 2);
    CHECK(t < 6000);
    printf("ohms, one down from autorange: %lu ms (model)\n", (unsigned long)t);

    // Presses during a step add up, and turn back; at the end the goal stays
    start(METER_OHM, 0, 6, 2, false);
    CHECK(meter_range_nudge(true, &label) == METER_NUDGE_SENT);
    pass(200);
    CHECK(meter_range_nudge(true, &label) == METER_NUDGE_SENT && !strcmp(label, meterfmt_range_label(METER_OHM, 4)));
    pass(200);
    until_idle();
    CHECK(u15.range == 4 && !meter_failed());
    pass(1000);
    CHECK(meter_range_nudge(true, &label) == METER_NUDGE_SENT && meter_range_nudge(true, &label) == METER_NUDGE_SENT);
    CHECK(meter_range_nudge(true, &label) == METER_NUDGE_END);  // 6 sought already
    pass(100);
    CHECK(meter_range_nudge(false, &label) == METER_NUDGE_SENT);
    until_idle();
    CHECK(u15.range == 5 && !meter_failed());

    // Mid-seek back to the range it was in: it goes round again, none refused as "back at the first"
    start(METER_DCV, 1, 4, 2, false);
    CHECK(meter_range_nudge(true, &label) == METER_NUDGE_SENT);
    pass(300);
    CHECK(meter_range_nudge(false, &label) == METER_NUDGE_SENT);
    until_idle();
    CHECK(u15.range == 2 && !meter_failed());

    // A range U15 doesn't have: once round, then back where it was, in manual
    start(METER_OHM, 0, 5, 5, true);
    CHECK(meter_range_nudge(true, &label) == METER_NUDGE_SENT);
    until_idle();
    CHECK(meter_failed() && u15.range == 5 && !u15.automatic);

    // A byte U15 didn't take is sent again
    start(METER_DCV, 1, 4, 2, false);
    u15.ignore = 1;
    nudge(true, 3);
    CHECK(u15.steps == 2);

    // Auto after a step; the key again from autorange. RANG's seek still goes by 0x06
    start(METER_DCV, 1, 4, 2, false);
    nudge(true, 3);
    CHECK(meter_autorange());
    pass(1500);
    CHECK(u15.automatic && u15.range == 2);
    CHECK(meter_seek_range(4));
    until_idle();
    CHECK(u15.range == 4 && u15.autos == 2 && !meter_failed());

    // The statistics start again, and say why; Clear says otherwise
    pass(1000);
    CHECK(session.n > 5);
    nudge(false, 3);
    CHECK(session.by_range);
    meter_clear_stats();
    CHECK(!session.by_range && !session.n);

    // Functions with one range or none: nothing sent.
    static const enum meter_func none[] = {METER_DCMV, METER_ACMV, METER_CONT, METER_DIODE, METER_FREQ, METER_CAP,
                                           METER_DCA, METER_ACA, METER_DCMA, METER_ACMA};
    for (unsigned i = 0; i < sizeof none / sizeof *none; i++) {
        target = none[i];
        session.n = 5;
        if (target != METER_DCA && target != METER_ACA) CHECK(!meter_range_step());  // in A it goes out, as stock's key
        CHECK(meter_range_nudge(true, &label) == METER_NUDGE_NONE && meter_range_nudge(false, &label) == METER_NUDGE_NONE);
        CHECK(session.n == 5);  // the statistics go on
    }
    CHECK(request == REQ_NONE);

    // The steps themselves: volts end at 2 V, ohms at 200 and 100 M
    CHECK(meterfmt_range_next(METER_ACV, 1, false) == METER_RANGE_END && meterfmt_range_next(METER_OHM, 0, false) == METER_RANGE_END);
    CHECK(meterfmt_range_next(METER_OHM, 6, true) == METER_RANGE_END && meterfmt_range_next(METER_OHM, 9, true) == METER_RANGE_END);
    CHECK(meterfmt_range_next(METER_CAP, 0, true) == METER_RANGE_NONE);

    printf("meter_range: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
