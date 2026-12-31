// Reset and vector table, shared by the loader and the main image.
#include <stdint.h>
#include "boardmap.h"
#include "gd32f303.h"

extern uint32_t _estack, _sidata, _sdata, _edata, _sbss, _ebss;
extern int main(void);
extern void SysTick_Handler(void);
extern void USART0_IRQHandler(void) __attribute__((weak));  // both images (log.c, loader.c)
extern void USART1_IRQHandler(void) __attribute__((weak));  // the loader has none: vector 0, never enabled
extern void USBD_LP_CAN0_RX0_IRQHandler(void);
void reset_handler(void);

// Faults hand the stacked frame (r0-r3, r12, lr, pc, xpsr) to fault_report() where an image has one (the main image's
// fault.c shows it); the watchdog then resets, which drops the power hold (review P10)
void fault_report(const uint32_t *frame) __attribute__((weak));

__attribute__((used, noreturn)) void fault_entry(const uint32_t *frame) {
    if (fault_report) fault_report(frame);
    for (;;) {
    }
}

__attribute__((naked)) static void default_handler(void) {
    __asm volatile("tst lr, #4\n\tite eq\n\tmrseq r0, msp\n\tmrsne r0, psp\n\tb fault_entry\n");
}

// Core exceptions, then only the peripheral IRQs a driver enables; the others stay 0 and disabled.
__attribute__((section(".vectors"), used)) static const void *const vectors[16 + USART1_IRQn + 1] = {
    &_estack, reset_handler, default_handler, default_handler, default_handler, default_handler,
    default_handler, 0, 0, 0, 0, default_handler, default_handler, 0, default_handler, SysTick_Handler,
    [16 + USBD_LP_CAN0_RX0_IRQn] = USBD_LP_CAN0_RX0_IRQHandler,
    [16 + USART0_IRQn] = USART0_IRQHandler,
    [16 + USART1_IRQn] = USART1_IRQHandler,
};

void reset_handler(void) {
    // Owon's bootloader jumps here with SysTick running and interrupts unmasked (bringup-notes, risk 1).
    __disable_irq();
    SysTick->CTRL = 0;
    for (int i = 0; i < 8; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
    // PA1 (power hold) high within microseconds of reset: GPIOA clock, level, then push-pull output
    RCU_APB2EN |= RCU_APB2_PA;
    GPIO_BOP(GPIOA) = GPIO_PIN_1;
    GPIO_CTL0(GPIOA) = (GPIO_CTL0(GPIOA) & ~0xF0U) | 0x20U;
    SCB->VTOR = (uint32_t)vectors;
    SCB->CPACR |= (3UL << 20) | (3UL << 22);  // FPU on
    for (uint32_t *s = &_sidata, *d = &_sdata; d < &_edata;) *d++ = *s++;
    for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;
    boardmap_init((const uint8_t *)OURS_BASE);  // before anything reads the unit's record or may write flash
    main();
    for (;;) {
    }
}
