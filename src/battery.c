#include "battery.h"

#include "hot.h"
#ifndef BATTERY_HOST_TEST
#include "gd32f303.h"
#include "hw.h"
#include "log.h"
#endif

// Cell mV = 1.2329 mV x counts - 139.4 mV: fitted to a run-down with the meter on the cell terminals (3.66-3.76 V,
// 2026-11-30) and two points near 4.16 V; within 6 mV. While charging the reading sits about 0.1 V high.
#define UV10_PER_COUNT 12329L  // 0.1 uV units
#define OFFSET_UV10 (-1394000L)
#define AVG_N BATTERY_AVG_N
#define PERIOD_MS 5

int battery_counts_to_mv(int counts) {
    long v = (long)counts * UV10_PER_COUNT + OFFSET_UV10;
    return v <= 0 ? 0 : (int)((v + 5000L) / 10000L);
}

int battery_mv_uncharged(int mv, bool charging) {
    if (!charging) return mv;
    return mv > BATTERY_CHARGE_OFFSET_MV ? mv - BATTERY_CHARGE_OFFSET_MV : 0;
}

bool battery_charge_update(struct battery_charge *c, bool pb0_low, uint32_t now_ms) {
    if (pb0_low == c->charging) {
        c->pending = false;
        return false;
    }
    if (!c->pending) {
        c->pending = true;
        c->since = now_ms;
        return false;
    }
    if (now_ms - c->since < (c->charging ? BATTERY_CHARGE_LEAVE_MS : BATTERY_CHARGE_ENTER_MS)) return false;
    c->charging = pb0_low;
    c->pending = false;
    return true;
}

// T = 25 + (V25 - V) / slope, V = sum / N x 3300 mV / 4096 (datasheet Rev 3.5 table 4-30, User Manual 12.4.11)
SLOW int battery_mcu_tenths(uint32_t sum) {
    const int32_t n = BATTERY_AVG_N * 4096, d = n * BATTERY_MCU_SLOPE_UV / 5000;  // a tenth of a degree, in 1/2n mV
    int32_t v = 2 * (BATTERY_MCU_V25_MV * n - (int32_t)(sum * 3300U));
    return 250 + (v + (v < 0 ? -d : d) / 2) / d;
}

// Typical Li-ion open-circuit curve under light load; stock's level thresholds span 3.54-4.06 V.
// Under load, 0 % at our power-off (powermgr.h PM_BATT_CRIT_MV); the points between are unverified
static const int16_t curve_mv[] = {3610, 3700, 3750, 3800, 3850, 3900, 4000, 4100, 4180};
static const int8_t curve_pc[] = {0, 5, 12, 20, 30, 42, 65, 85, 100};

int battery_mv_to_percent(int mv) {
    const int n = (int)(sizeof curve_mv / sizeof curve_mv[0]);
    if (mv <= curve_mv[0]) return 0;
    if (mv >= curve_mv[n - 1]) return 100;
    for (int i = 1; i < n; i++) {
        if (mv <= curve_mv[i]) {
            int span = curve_mv[i] - curve_mv[i - 1];
            return curve_pc[i - 1] + (curve_pc[i] - curve_pc[i - 1]) * (mv - curve_mv[i - 1]) / span;
        }
    }
    return 100;
}

#ifndef BATTERY_HOST_TEST

static uint32_t sum, sum_pc3, sum_mcu, count, last_ms, log_ms;
static uint32_t mcu_last;  // the last AVG_N readings of the MCU's sensor added up, 0 before
static int raw_avg = -1, pc3_avg = -1;
static int busy;
static struct battery_charge charge;

// Stock's setup, as read from the chip while stock's app had run (it does not survive a power cycle):
// PC3/PC5 analog, scan mode, inserted ranks ch15 then ch13, long sample times, software trigger. Ours adds the MCU's
// temperature sensor (ch16) as the last rank, so IDATA0 and IDATA1 stay the battery and PC3.
SLOW void battery_init(void) {
    RCU_APB2EN |= RCU_APB2_ADC0 | RCU_APB2_PC;
    // Stock's ADC clock APB2/12 = 10 MHz (ADCPSC 0101); left alone it is /2 = 60 MHz, above the 40 MHz limit
    RCU_CFG0 = (RCU_CFG0 & ~(RCU_CFG0_ADCPSC_LO | RCU_CFG0_ADCPSC_2)) | (1U << 14) | RCU_CFG0_ADCPSC_2;
    GPIO_CTL0(GPIOC) &= ~((0xFU << 12) | (0xFU << 20));  // PC3, PC5: analog input
    if (!(ADC0_CTL1 & ADC_CTL1_ADCON)) {
        ADC0_CTL0 = 0x100U;      // scan
        ADC0_SAMPT0 = 0x30C00U;  // ch13, ch15: 71.5 cycles
        ADC0_ISQ = 0x16BC00U;    // two inserted conversions: ch15, ch13
        ADC0_CTL1 = 0xF000U | ADC_CTL1_ADCON;
        for (volatile int i = 0; i < 2000; i++) {}  // > 14 ADC clocks before calibration
        ADC0_CTL1 |= ADC_CTL1_RSTCLB;
        for (int i = 0; i < 100000 && (ADC0_CTL1 & ADC_CTL1_RSTCLB); i++) {}
        ADC0_CTL1 |= ADC_CTL1_CLB;
        for (int i = 0; i < 100000 && (ADC0_CTL1 & ADC_CTL1_CLB); i++) {}
        log_printf("battery: ADC0 set up and calibrated (CTL1 %08lX)", (unsigned long)ADC0_CTL1);
    }
    ADC0_SAMPT0 |= 7U << 18;  // ch16: 239.5 cycles, 24 us at 10 MHz (the datasheet asks for 17.1 us)
    ADC0_ISQ = 0x2835E0U;     // three inserted conversions: ch15, ch13, ch16 (IL = 2, ISQ1-ISQ3)
    ADC0_CTL1 |= ADC_CTL1_TSVREN;
    for (volatile int i = 0; i < 2000; i++) {}  // the sensor's start-up, *likely* 10 us (no figure in the datasheet)
    ADC0_STAT = 0;
    ADC0_CTL1 |= ADC_CTL1_SWICST;
    busy = 1;
    if (BATTERY_PB0_ENABLE) {
        RCU_APB2EN |= RCU_APB2_PB;
        gpio_config(GPIOB, GPIO_PIN_0, GPIO_IN_PULLUP);  // as stock (0803F59A)
        charge.charging = !(GPIO_ISTAT(GPIOB) & GPIO_PIN_0);
        log_printf("battery: PB0 %s at start", charge.charging ? "low (charging)" : "high");
    }
}

bool battery_charging(void) { return BATTERY_PB0_ENABLE && charge.charging; }

void battery_poll(uint32_t now) {
    if (BATTERY_PB0_ENABLE && battery_charge_update(&charge, !(GPIO_ISTAT(GPIOB) & GPIO_PIN_0), now)) {
        log_printf("battery: PB0 %s: %d counts, %d mV", charge.charging ? "low, charging" : "high, not charging",
                   raw_avg, battery_mv());
    }
    if (!busy || now - last_ms < PERIOD_MS || !(ADC0_STAT & ADC_STAT_EOIC)) return;
    last_ms = now;
    sum += ADC0_IDATA0 & 0xFFFU;
    sum_pc3 += ADC0_IDATA1 & 0xFFFU;  // rank 1, ch13: stock's "tempertur" (0803F4AC)
    sum_mcu += ADC0_IDATA2 & 0xFFFU;
    if (++count == AVG_N) {
        raw_avg = (int)((sum + AVG_N / 2) / AVG_N);
        pc3_avg = (int)((sum_pc3 + AVG_N / 2) / AVG_N);
        mcu_last = sum_mcu;
        sum = sum_pc3 = sum_mcu = count = 0;
        if (now - log_ms >= 60000U || log_ms == 0) {
            log_ms = now ? now : 1;
            log_printf("battery: %d counts, %d mV, %d%%", raw_avg, battery_mv(), battery_percent());
        }
    }
    ADC0_STAT = 0;
    ADC0_CTL1 |= ADC_CTL1_SWICST;
}

int battery_raw(void) { return raw_avg; }
int battery_pc3_raw(void) { return pc3_avg; }
uint32_t battery_mcu_sum(void) { return mcu_last; }
int battery_mv(void) {
    return raw_avg < 0 ? -1 : battery_mv_uncharged(battery_counts_to_mv(raw_avg), battery_charging());
}
int battery_percent(void) { return raw_avg < 0 ? -1 : battery_mv_to_percent(battery_mv()); }

#endif
