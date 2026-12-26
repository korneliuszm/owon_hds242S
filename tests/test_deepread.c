// Host test of src/deepread.c through scope.c and the stock backend on a fake FPGA: stock's sequence (08023F00), the
// two reads discarded at the start (not per block), timeouts, and the pause and restart around a two-channel read.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "boardmap.h"
#include "deepread.h"
#include "scope.h"
#include "scope_hw.h"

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

// 3 on the 1 MB board: 11 = 1 repeated until 4E (scope_hw_stock.c wait_mode); the fake takes the third, so every later
// write is three places on
static unsigned is_1m_pokes;

// --- fakes ---------------------------------------------------------------------------------------------

static uint32_t now_ms;
uint32_t board_millis(void) { return now_ms++; }  // every poll costs 1 ms
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("  (log)\n");
}

static bool never_4e, never_3b;
static uint16_t regs[256];
static uint32_t writes[2048], nwrites;
static unsigned pokes;  // 11 = 1 written in deep-read mode
static uint32_t stream[2];  // next value index of 0x4B, 0x4C

void fpga_write(uint8_t r, uint16_t v) {
    regs[r] = v;
    if (nwrites < sizeof writes / sizeof writes[0]) writes[nwrites++] = (uint32_t)r << 16 | v;
    if (r == 0x11 && v == 1 && regs[0x39] == 1) pokes++;
    if (r == 0x3A) stream[0] = stream[1] = 0;  // a readout starts the streams at the record's start
}

uint16_t fpga_read(uint8_t r) {
    switch (r) {
    case 0x4E: return !never_4e && regs[0x39] == 1 && (!is_1m_pokes || pokes >= 3);  // the first pokes are ignored there
    case 0x3B: return !never_3b && regs[0x3A] == 1;
    case 0x3E: return regs[0x2D] == 1;  // stopped once 2D = 1
    case 0x4B:
    case 0x4C: {  // as measured: two reads that aren't samples (0, stale), then sample 0, 1, ... in order
        uint32_t k = stream[r - 0x4B]++;
        if (k < 2) return 0xFF00 | (k ? 0x5A : 0);
        return (uint16_t)(0xFF00 | (uint8_t)((k - 2) * 7 + (r == 0x4C ? 100 : 0)));  // high byte ignored
    }
    default: return 0;
    }
}

static int8_t value(int ch, uint32_t k) { return (int8_t)(uint8_t)(k * 7 + (ch == 2 ? 100 : 0)); }

static void reset(void) {
    nwrites = 0;
    never_4e = never_3b = false;
    pokes = 0;
}

static bool running(void) {
    struct scope_info i;
    scope_info(&i);
    return i.running;
}

static unsigned count(uint32_t w) {
    unsigned n = 0;
    for (uint32_t i = 0; i < nwrites; i++) n += writes[i] == w;
    return n;
}

// The record read's own writes: from 39 = 1 to the 4D = 1 that ends it; *after: where the writes after it start
static const uint32_t *record_writes(uint32_t *n, uint32_t *after) {
    uint32_t i = 0, j;
    while (i < nwrites && writes[i] != 0x390001) i++;
    for (j = i; j < nwrites && writes[j] != 0x4D0001; j++) {}
    *n = j < nwrites ? j + 1 - i : 0;
    *after = j + 1;
    return &writes[i];
}

// scope_deep_restore ran once after the read: paused or stopped, the window put back ends with 11 = 1 (a running
// read's restart afterwards is a full setup, 10 = 1, and no restore)
static bool restored_after(uint32_t from) {
    unsigned n = 0;
    for (uint32_t i = from; i < nwrites; i++) n += writes[i] == 0x110001;
    return n == 1;
}

static int8_t out[DEEP_LEN];


static void test_sequence(void) {
    reset();
    CHECK(running() && !scope_paused());
    CHECK(deep_read(1, out, DEEP_LEN) == (int)DEEP_LEN);
    // Running: paused for the read (2D = 1, so 11 = 1 as when stopped), restarted after. 39 = 1, window 22-25,
    // 11 = 1, 3A = 1; after the blocks 39 = 0, 4D = 1
    static const uint32_t want[] = {0x390001,
#if V12
                                    0x110001, 0x110001, 0x110001,
#endif
                                    0x220000, 0x230000, 0x1C0000, 0x1D0000, 0x1E0001, 0x1F0000,
                                    0x201F40, 0x210000, 0x250001, 0x110001, 0x3A0001, 0x390000, 0x4D0001};
    uint32_t n, after;
    const uint32_t *w = record_writes(&n, &after);
    CHECK(n == sizeof want / sizeof want[0] + is_1m_pokes && w[0] == want[0]);
    for (unsigned i = 1; i <= is_1m_pokes; i++) CHECK(w[i] == 0x110001);  // none on the 512 KB boards
    CHECK(memcmp(w + 1 + is_1m_pokes, want + 1, sizeof want - sizeof want[0]) == 0);
    CHECK(writes[0] == 0x2D0001 && w == &writes[1]);  // the pause first
    CHECK(restored_after(after) && count(0x2D0001) == 1 && count(0x2D0000) == 1 && running() && !scope_paused());
    // Two discarded reads at the start only: every sample in order, none lost between blocks of 600
    bool ok = true;
    for (uint32_t i = 0; i < DEEP_LEN; i++) ok = ok && out[i] == value(1, i);
    CHECK(ok);

    // Stopped: 11 = 1 after the window, before 3A
    scope_run(false);
    reset();
    CHECK(deep_read(2, out, 100) == 100);
    w = record_writes(&n, &after);
    CHECK(w == writes && n == 14 + is_1m_pokes && w[9 + is_1m_pokes] == 0x250001 && w[10 + is_1m_pokes] == 0x110001 && w[11 + is_1m_pokes] == 0x3A0001);
    CHECK(out[0] == value(2, 0) && out[99] == value(2, 99));
    CHECK(restored_after(after) && count(0x2D0000) == 0 && !running());
}

static void test_timeouts(void) {
    reset();
    never_4e = true;
    CHECK(deep_read(1, out, 10) == -1);
    uint32_t n, after;
    const uint32_t *w = record_writes(&n, &after);
    // The 1 MB board writes 11 = 1 every ms while it waits for 4E
    CHECK(w[0] == 0x390001 && w[n - 2] == 0x390000 && w[n - 1] == 0x4D0001 && restored_after(after));
    CHECK(is_1m_pokes ? n > 100 && w[1] == 0x110001 && w[n - 3] == 0x110001 : n == 3);
    reset();
    never_3b = true;
    CHECK(deep_read(1, out, 10) == -1);
    w = record_writes(&n, &after);
    CHECK(n == 14 + is_1m_pokes && w[n - 1] == 0x4D0001 && restored_after(after));
}

static void test_hold(void) {
    scope_run(true);
    reset();
    bool held = deep_hold();
    CHECK(held && count(0x2D0001) == 1 && scope_paused() && running());  // paused, still running to the screen and the status
    CHECK(!deep_hold() && count(0x2D0001) == 1);  // nested (a read inside a lease): nothing more
    CHECK(deep_read(1, out, 10) == 10 && count(0x2D0001) == 1 && count(0x2D0000) == 0 && scope_paused());  // left paused
    uint32_t n, after;
    record_writes(&n, &after);
    CHECK(n == 14 + is_1m_pokes && restored_after(after));
    deep_resume(held);
    CHECK(count(0x2D0000) == 1 && running() && !scope_paused());
    scope_run(false);
    reset();
    held = deep_hold();
    CHECK(!held && count(0x2D0001) == 0);
    deep_resume(held);
    CHECK(count(0x2D0000) == 0 && !running());
}

// A backend that never reports its record ready, as our gateware's: the read's own stamp must do, or the Modbus
// diagnostics and the decode log, which date a record by it, see every record at time 0
static uint32_t us_now;
static uint32_t fake_us(void) { return us_now += 10; }
static bool silent_record(int ch, int8_t *dst, uint32_t first, unsigned n, uint32_t len, struct deep_info *d) {
    (void)ch, (void)first, (void)len, (void)d;
    memset(dst, 0, n);
    return true;
}
static void test_ready_stamp(void) {
    static struct scope_hw silent;
    const struct scope_hw *was = scope_hw;
    silent = *was;
    silent.record = silent_record;
    scope_hw = &silent;
    deep_set_clock(fake_us);
    for (int i = 0; i < 2; i++) {  // the second too: no stamp left over from the first
        CHECK(deep_read(1, out, 100) == 100);
        const struct deep_info *d = deep_stats();
        CHECK(d->ready_us > d->start_us && d->ready_us < d->done_us);
    }
    deep_set_clock(NULL);
    scope_hw = was;
}

int main(void) {
    static uint8_t mem[STAGE0_BASE_1M + FLASH_PAGE - OURS_BASE];  // our stage 0's pages, for boardmap.c
    for (int m1 = 0; m1 < 2; m1++) {
        const struct stage0_tag tag = {STAGE0_TAG_MAGIC, STAGE0_VERSION_1M};
        if (m1) memcpy(mem + (STAGE0_BASE_1M - OURS_BASE) + STAGE0_TAG_OFF, &tag, sizeof tag);
        boardmap_init(mem);
        CHECK(boardmap()->is_1m == (m1 == 1));
        is_1m_pokes = m1 ? 3 : 0;
        scope_init();  // running in Auto
        test_sequence();
        test_timeouts();
        test_hold();
        test_ready_stamp();
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
