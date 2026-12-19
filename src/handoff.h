// Passing control between the loader and the main image by a jump, never a system reset: a reset returns
// PA1 (power hold) to an input, and the board likely switches off before the bootloader drives it again.
#ifndef HANDOFF_H
#define HANDOFF_H

#include <stdbool.h>
#include <stdint.h>

// A plausible vector table at base: stack pointer in RAM, Thumb reset vector inside [base, limit).
bool handoff_vectors_ok(uint32_t base, uint32_t limit);

// Interrupts and SysTick off, USB (if started) detached for about 100 ms, then into base's reset vector.
// mailbox: written to MAILBOX first (0 clears it). Never returns.
__attribute__((noreturn)) void handoff_jump(uint32_t base, uint32_t mailbox);

#endif
