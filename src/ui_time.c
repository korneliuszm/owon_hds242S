#include "ui_time.h"

#include <stdbool.h>
#include <stdint.h>

#include "gd32f303.h"
#include "hw.h"
#include "log.h"
#include "ui/gfx.h"

static uint32_t t0, mhz;
static unsigned logged;  // bit per screen
static bool timing;

static uint32_t cycles(void) { return DWT->CYCCNT; }

void ui_time_begin(int screen) {
    timing = !(logged >> screen & 1U);
    if (!timing) return;
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    mhz = rcu_ck_sys() / 1000000U;
    if (!mhz) mhz = 1;
    gfx_prof_start(cycles);
    t0 = cycles();
}

void ui_time_end(int screen) {
    if (!timing) return;
    uint32_t total = cycles() - t0;
    gfx_prof_t p = gfx_prof_stop();
    timing = false;
    logged |= 1U << screen;
    static const char *const names[] = {"scope", "meter", "generator"};
    log_printf("ui: %s draw %lu us = clear %lu + fill %lu + text %lu + rest %lu (widgets, formatting)", names[screen],
               total / mhz, p.clear / mhz, p.fill / mhz, p.text / mhz, (total - p.clear - p.fill - p.text) / mhz);
}
