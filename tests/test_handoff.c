// Host test of src/handoff.c: which vector tables pass, and the jump: the mailbox, the 100 ms detached timed by a fake
// cycle counter, and the wait's cap should that counter stand still. The source is taken as it is, its last two
// instructions included, so the loaders' bytes don't depend on this test.
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "fake_gd32.h"
#include "board.h"
#include "handoff.h"
#include "hw.h"
#include "layout.h"
#include "usb.h"

static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

// --- the core and the board ------------------------------------------------------------------------------

fake_dwt_t fake_dwt;
fake_coredebug_t fake_coredebug;
static struct { uint32_t CTRL; } systick;
static struct { uint32_t ICER[8], ICPR[8]; } nvic;
static struct { uint32_t ICSR; } scb;
static uint32_t mail[2], vectors[2], base_read;
static uint32_t ahb, step, passes, passes_max;  // STEP: cycles a pass of the wait takes; 0 stands still
static bool attached, irqs_off, detached_quiet;
static jmp_buf out;
static uint32_t got_sp, got_entry;

static uint32_t vector(uint32_t addr) {
    base_read = addr & ~4U;
    return vectors[addr >> 2 & 1U];
}
uint32_t rcu_ck_ahb(void) { return ahb; }
bool usb_detach(void) {
    detached_quiet = irqs_off && systick.CTRL == 0;
    return attached;
}
void board_watchdog_feed(void) {
    if (++passes > passes_max) longjmp(out, 2);  // the wait never ends
    bool on = (fake_dwt.CTRL & DWT_CTRL_CYCCNTENA_Msk) && (fake_coredebug.DEMCR & CoreDebug_DEMCR_TRCENA_Msk);
    if (on) fake_dwt.CYCCNT += step;
}
__attribute__((noreturn)) static void land(uint32_t sp, uint32_t entry) {
    got_sp = sp, got_entry = entry;
    longjmp(out, 1);
}

#undef REG32
#define REG32(a) vector(a)
#define SysTick (&systick)
#define NVIC (&nvic)
#define SCB (&scb)
#define SCB_ICSR_PENDSTCLR_Msk (1UL << 25)
#define __disable_irq() (irqs_off = true)
// "__asm volatile(msr msp, sp; bx entry)" lands here; volatile alone stays the keyword
#define __asm
#define volatile(...) land(sp, entry)

// Twice: the vector check compares with the mailbox's address, the jump writes to it, which needs memory here
#define handoff_jump jump_unused
#include "handoff.c"
#undef handoff_jump
#define handoff_vectors_ok vectors_unused
#undef MAILBOX
#define MAILBOX mail
#include "handoff.c"
#undef handoff_vectors_ok
#undef volatile
#undef __asm

// --- tests -----------------------------------------------------------------------------------------------

static bool vectors_ok(uint32_t sp, uint32_t reset) {
    vectors[0] = sp, vectors[1] = reset;
    bool ok = handoff_vectors_ok(APP_BASE_512K, APP_BASE_512K + 0x1000U);
    CHECK(base_read == APP_BASE_512K);
    return ok;
}

static void test_vectors(void) {
    const uint32_t top = MAILBOX_ADDR, in = APP_BASE_512K + 0x141U, end = APP_BASE_512K + 0x1000U;
    CHECK(vectors_ok(top, in) && vectors_ok(0x20000008U, in));
    CHECK(!vectors_ok(0x20000000U, in) && !vectors_ok(0x1FFFFFF8U, in) && !vectors_ok(0, in));  // no room below it
    CHECK(!vectors_ok(top + 8U, in) && !vectors_ok(0x20010000U, in));                          // over the mailbox
    CHECK(!vectors_ok(top - 4U, in) && !vectors_ok(top - 1U, in));                              // not of 8 bytes
    CHECK(!vectors_ok(top, in - 1U));                                                           // not Thumb
    CHECK(vectors_ok(top, APP_BASE_512K | 1U) && vectors_ok(top, end - 1U));                         // the image's ends
    CHECK(!vectors_ok(top, APP_BASE_512K - 1U) && !vectors_ok(top, end | 1U) && !vectors_ok(top, 1U));
    CHECK(!vectors_ok(0xFFFFFFFFU, 0xFFFFFFFFU) && !vectors_ok(top, 0xFFFFFFFFU) && !vectors_ok(0, 0));  // erased, zeros
}

// A jump from a unit with interrupts pending; false when the wait didn't end
static bool jump(uint32_t hz, uint32_t cycles, uint32_t cyccnt, bool usb, uint32_t word) {
    ahb = hz, step = cycles, attached = usb;
    passes = 0, passes_max = hz / 10U + 10U;
    fake_dwt.CTRL = 0, fake_dwt.CYCCNT = cyccnt, fake_coredebug.DEMCR = 0;
    systick.CTRL = 7, scb.ICSR = 0, irqs_off = detached_quiet = false;
    memset(&nvic, 0, sizeof nvic);
    memset(mail, 0x55, sizeof mail);
    vectors[0] = MAILBOX_ADDR, vectors[1] = APP_BASE_512K + 0x141U;
    got_sp = got_entry = base_read = 0;
    int how = setjmp(out);
    if (!how) handoff_jump(APP_BASE_512K, word);
    return how == 1;
}

static void test_jump(void) {
    const uint32_t HZ = 1000000U, WAIT = HZ / 10U;
    CHECK(jump(HZ, 7, 0, true, MAILBOX_LOADER));
    CHECK(got_sp == MAILBOX_ADDR && got_entry == APP_BASE_512K + 0x141U && base_read == APP_BASE_512K);
    CHECK(mail[0] == MAILBOX_LOADER && mail[1] == ~MAILBOX_LOADER);
    CHECK(irqs_off && detached_quiet && scb.ICSR == SCB_ICSR_PENDSTCLR_Msk);
    for (int i = 0; i < 8; i++) CHECK(nvic.ICER[i] == 0xFFFFFFFFU && nvic.ICPR[i] == 0xFFFFFFFFU);
    CHECK(fake_dwt.CYCCNT >= WAIT && fake_dwt.CYCCNT < WAIT + 2 * 7);  // 100 ms, to a pass, by the counter
    CHECK(passes == (WAIT + 6U) / 7U + 1U);                            // the watchdog fed at each, and once after
    const uint32_t late = 0U - WAIT / 2U;                              // the counter wraps half-way
    CHECK(jump(HZ, 7, late, true, 0) && fake_dwt.CYCCNT - late >= WAIT && fake_dwt.CYCCNT - late < WAIT + 2 * 7);
    CHECK(mail[0] == 0 && mail[1] == 0xFFFFFFFFU);
    CHECK(jump(HZ, 0, 1234, true, 0) && passes == WAIT + 1U);          // a counter that stands still: the cap
    CHECK(jump(120000000U, 0, 0, true, 0) && passes == 12000001U);     // at the scope's clock
    CHECK(jump(HZ, 7, 0, false, 0) && passes == 1);                    // USB never started: no wait
}

int main(void) {
    test_vectors();
    test_jump();
    printf("handoff: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
