// battery.c itself on a fake ADC0: the MCU's temperature sensor rides as the third inserted rank, and the battery (PC5)
// and PC3 read as they do without it. The registers are gd32f303.h's, on plain memory.
#include <stdio.h>
#include <string.h>

#include "gd32f303.h"
#undef REG32
#define REG32(addr) (*fake_reg((uint32_t)(addr)))
static volatile uint32_t *fake_reg(uint32_t addr) {
    static uint32_t mem[0x12000 / 4];  // APB2, and the RCU behind it
    static uint32_t other;
    return addr >= 0x40010000U && addr < 0x40022000U ? &mem[(addr - 0x40010000U) / 4U] : &other;
}

#include "../src/battery.c"

static int fails;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                              \
        }                                                         \
    } while (0)

void log_printf(const char *fmt, ...) { (void)fmt; }
void gpio_config(uint32_t port, uint32_t pins, uint32_t mode) { (void)port, (void)pins, (void)mode; }

static int conversions, last[3];
static uint32_t sampling[18];  // each channel's SPTn as it last converted
static uint16_t volts[18];

// What the chip does once started: every rank of the inserted group in turn (STM32F1's layout, gd32f303.h)
static void adc(void) {
    uint32_t c = ADC0_CTL1, isq = ADC0_ISQ, n = (isq >> 20 & 3U) + 1U;
    volatile uint32_t *data[] = {&ADC0_IDATA0, &ADC0_IDATA1, &ADC0_IDATA2};
    if (!(c & ADC_CTL1_SWICST) || !(c & ADC_CTL1_ADCON)) return;
    CHECK(n <= 3U && (ADC0_CTL0 & 0x100U));  // scan: without it only the first rank converts
    for (uint32_t i = 0; i < n; i++) {
        uint32_t ch = isq >> 5U * (4U - n + i) & 31U;
        if (ch < 10U || ch > 16U) return;  // no conversion counted: the checks below fail
        sampling[ch] = ADC0_SAMPT0 >> 3U * (ch - 10U) & 7U;
        *data[i] = ch == 16U && !(c & ADC_CTL1_TSVREN) ? 0U : volts[ch];
        last[i] = (int)ch;
    }
    conversions++;
    ADC0_CTL1 = c & ~ADC_CTL1_SWICST;
    ADC0_STAT |= ADC_STAT_EOIC;
}

static void run(uint32_t *now, int ms) {
    for (int i = 0; i < ms; i++) {
        adc();
        battery_poll(++*now);
    }
}

int main(void) {
    uint32_t now = 1000;
    for (int warm = 0; warm < 2; warm++) {  // a cold start, and one after Owon's bootloader left the ADC on
        ADC0_CTL1 = warm ? 0xF000U | ADC_CTL1_ADCON : 0U;
        ADC0_CTL0 = warm ? 0x100U : 0U;
        ADC0_SAMPT0 = warm ? 0x30C00U : 0U;
        ADC0_ISQ = warm ? 0x16BC00U : 0U;
        battery_init();
        CHECK(RCU_APB2EN & RCU_APB2_ADC0);
        volts[15] = 3166, volts[13] = 1255, volts[16] = 1744;
        if (!warm) CHECK(battery_mcu_sum() == 0 && battery_raw() == -1 && battery_pc3_raw() == -1);
        conversions = 0;
        run(&now, 64 * PERIOD_MS + 10);
        CHECK(conversions >= 64 && conversions <= 68);  // one group a period, as before
        CHECK(last[0] == 15 && last[1] == 13 && last[2] == 16);
        CHECK(sampling[15] == 6U && sampling[13] == 6U);  // stock's 71.5 cycles, unchanged
        CHECK(sampling[16] == 7U);  // 239.5 cycles at 10 MHz: 24 us, the sensor asks for 17.1
        CHECK(battery_raw() == 3166 && battery_pc3_raw() == 1255);
        CHECK(battery_mcu_sum() == 64U * 1744U);
        // A swing of the sensor moves neither of the others
        volts[16] = 4095;
        run(&now, 2 * 64 * PERIOD_MS);
        CHECK(battery_raw() == 3166 && battery_pc3_raw() == 1255 && battery_mcu_sum() == 64U * 4095U);
        volts[16] = 1744;
        run(&now, 2 * 64 * PERIOD_MS);
    }
    CHECK(battery_mcu_tenths(64U * 1744U) == 250);          // 1405.1 mV: V25
    CHECK(battery_mcu_tenths(64U * 1632U) == 450);          // 1314.8 mV, 90.2 less
    CHECK(battery_mcu_tenths(64U * 1884U) == -1);           // 1517.8 mV, 112.8 more
    CHECK(battery_mcu_tenths(64U * 4095U) == -3959 && battery_mcu_tenths(1) == 3372);  // no overflow at the ends
    for (uint32_t s = 64U * 1000U; s < 64U * 2500U; s += 7U) CHECK(battery_mcu_tenths(s) >= battery_mcu_tenths(s + 7U));
    printf("%s\n", fails ? "FAILED" : "battery_adc: ok");
    return fails ? 1 : 0;
}
