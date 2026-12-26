// Stage 0, the page Owon's bootloader jumps to (docs/loader-and-updates.md). Changed only with a layout change (once
// by a migration image, else over SWD): no USB, no flash writes, no peripherals beyond the power hold. It picks the
// loader slot to start (slots.c), else the main image. Mailbox and RAM above the stack are left alone for whoever
// it starts.
#include <stdint.h>

#include "gd32f303.h"
#include "layout.h"
#include "slots.h"
#include "stage0_board.h"

extern uint32_t _estack;
void stage0_reset(void);

__attribute__((section(".vectors"), used)) static const void *const vectors[2] = {&_estack, stage0_reset};

// Read by the tools (mkinstall.py, mcuflash.py): the page's version, 1 for the first build without it
const struct stage0_tag stage0_tag __attribute__((section(".stage0_tag"), used)) = {STAGE0_TAG_MAGIC, STAGE0_VERSION};

static void feed(void) { FWDGT_CTL = FWDGT_KEY_RELOAD; }

__attribute__((noreturn)) static void jump(uint32_t base) {
    uint32_t sp = REG32(base), entry = REG32(base + 4U);
    __asm volatile("msr msp, %0\n\tbx %1" : : "r"(sp), "r"(entry) : "memory");
    __builtin_unreachable();
}

// F2 held (the key between PC2 and PE1, keys.c): boot the other loader slot, the way back from a bad loader
static bool rollback_key(void) {
    RCU_APB2EN |= RCU_APB2_PC | RCU_APB2_PE;
    GPIO_BOP(GPIOC) = GPIO_PIN_2;
    GPIO_CTL0(GPIOC) = (GPIO_CTL0(GPIOC) & ~0xF00U) | 0x700U;  // PC2 open-drain output, low below
    GPIO_CTL0(GPIOE) = (GPIO_CTL0(GPIOE) & ~0xF0U) | 0x80U;    // PE1 input with pull-up
    GPIO_BOP(GPIOE) = GPIO_PIN_1;
    GPIO_BC(GPIOC) = GPIO_PIN_2;
    for (volatile unsigned n = 0; n < 20000U; n++) {  // the pull-up settles in microseconds
    }
    bool down = (GPIO_ISTAT(GPIOE) & GPIO_PIN_1) == 0;
    GPIO_BOP(GPIOC) = GPIO_PIN_2;
    return down;
}

// Nothing to start: the Play/Pause light blinks fast, the power key held about a second switches off
__attribute__((noreturn)) static void halt(void) {
    RCU_APB2EN |= RCU_APB2_PB;
    GPIO_BOP(GPIOB) = GPIO_PIN_9;
    GPIO_CTL1(GPIOB) = (GPIO_CTL1(GPIOB) & ~0xF0U) | 0x20U;
    GPIO_CTL0(GPIOA) = (GPIO_CTL0(GPIOA) & ~0xFU) | 0x8U;  // PA0: power key, pull-down
    GPIO_BC(GPIOA) = GPIO_PIN_0;
    SysTick->LOAD = 0xFFFFFFU;  // free-running on the core clock: a lap is about 0.14 s at 120 MHz
    SysTick->VAL = 0;
    SysTick->CTRL = 5U;
    unsigned held = 0;
    bool armed = false;  // the key that switched the scope on may still be down
    for (;;) {
        feed();
        if (!(SysTick->CTRL & (1U << 16))) continue;
        GPIO_OCTL(GPIOB) ^= GPIO_PIN_9;
        bool key = (GPIO_ISTAT(GPIOA) & GPIO_PIN_0) != 0;
        if (!key) armed = true;
        held = key && armed ? held + 1U : 0U;
        if (held >= 8U) GPIO_BC(GPIOA) = GPIO_PIN_1;
    }
}

void stage0_reset(void) {
    __disable_irq();  // Owon's bootloader leaves SysTick running and interrupts unmasked
    SysTick->CTRL = 0;
    RCU_APB2EN |= RCU_APB2_PA;
    GPIO_BOP(GPIOA) = GPIO_PIN_1;  // power hold first, as startup.c
    GPIO_CTL0(GPIOA) = (GPIO_CTL0(GPIOA) & ~0xF0U) | 0x20U;
    feed();
    struct slots s;
    slots_scan(SLOTS_MEM, &s);
    int pick = slots_pick(&s, s.slot[0].valid && s.slot[1].valid && rollback_key());
    if (pick >= 0) jump(SLOT_BASE(pick));
    if (slots_app_ok(SLOTS_MEM, feed)) jump(APP_BASE);
    halt();
}
