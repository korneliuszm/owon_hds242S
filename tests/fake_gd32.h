// Stands in for src/gd32f303.h in host tests of settings.c (forced with -include; its guard keeps the real one out):
// the cycle counter and debug enable settings.c touches, as plain memory.
#ifndef GD32F303_H
#define GD32F303_H

#include <stdint.h>

typedef struct {
    volatile uint32_t CTRL, CYCCNT;
} fake_dwt_t;
typedef struct {
    volatile uint32_t DEMCR;
} fake_coredebug_t;
extern fake_dwt_t fake_dwt;
extern fake_coredebug_t fake_coredebug;
#define DWT (&fake_dwt)
#define CoreDebug (&fake_coredebug)
#define DWT_CTRL_CYCCNTENA_Msk 1U
#define CoreDebug_DEMCR_TRCENA_Msk (1U << 24)
// hw.h's inline helpers name these; settings.c calls none of them
#define REG32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define GPIO_ISTAT(port) REG32((port) + 0x08U)
#define GPIO_BOP(port) REG32((port) + 0x10U)
#define GPIO_BC(port) REG32((port) + 0x14U)
#define FWDGT_CTL REG32(0x40003000U)
#define FWDGT_KEY_RELOAD 0xAAAAU

#endif
