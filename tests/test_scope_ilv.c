// scope.c's interleave trims (ilv.h) on a fake FPGA: B3, B4-B7, 5A and D0 follow them for CH1's range, zero trims
// are stock's values.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "scope.h"

uint8_t rec_image[0x674];  // zeroed: scope.c's fallbacks (stock's values on this unit)
static uint16_t regs[256];
static int failures, checks;

void fpga_write(uint8_t index, uint16_t value) { regs[index] = value; }
uint16_t fpga_read(uint8_t index) { return index == 0x3B || index == 0x4E ? 1 : 0; }
uint32_t board_millis(void) {
    static uint32_t t;
    return t++;
}
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

#define CHECK(cond, ...)                                                 \
    do {                                                                 \
        checks++;                                                        \
        if (!(cond)) {                                                   \
            failures++;                                                  \
            printf("%s:%d: CHECK(%s) failed: ", __FILE__, __LINE__, #cond); \
            printf("" __VA_ARGS__);                                      \
            printf("\n");                                                \
        }                                                                \
    } while (0)

int main(void) {
    scope_init();  // CH1 1 V/div (range 6), one channel: B3 = -9, 5A = 59 - 15
    CHECK(regs[0xB3] == 0xFFF7 && regs[0xB4] == 0x76 && regs[0x5A] == 0x3A4 && regs[0xD0] == 0x12, "boot: B3 %04X 5A %04X",
          regs[0xB3], regs[0x5A]);
    CHECK(ilv_is_zero(scope_ilv()), "zero at boot");

    struct ilv_cal c;
    memset(&c, 0, sizeof c);
    c.r[6].db3 = 1;  // 1 V/div = range 6
    c.r[6].d5a = -3;
    c.r[5].d5a = 5;  // 500 mV/div
    CHECK(scope_set_ilv(&c), "valid trims accepted");
    CHECK(regs[0xB3] == 0xFFF8 && regs[0xB4] == 119 && regs[0xB5] == 119 && regs[0xB6] == (uint16_t)-119,
          "1 V: B3 %04X B4 %04X B6 %04X", regs[0xB3], regs[0xB4], regs[0xB6]);
    CHECK(regs[0x5A] == 0x3A1 && regs[0x59] == 0x3B3, "1 V: 5A %04X 59 %04X", regs[0x5A], regs[0x59]);
    CHECK(regs[0xD0] == 0x12, "D0 untouched without a d0 trim");

    scope_set_range(5);  // 500 mV: its own trim (5A +5, B3 stock's)
    CHECK(regs[0xB3] == 0xFFF7 && regs[0x5A] == 0x3AE - 15 + 5, "500 mV: B3 %04X 5A %04X", regs[0xB3], regs[0x5A]);

    c.r[2].db3 = 2;  // 50 mV/div: the lower ranges have their own
    scope_set_ilv(&c);
    scope_set_range(2);
    CHECK(regs[0xB3] == 0xFFF9, "50 mV: B3 %04X", regs[0xB3]);
    scope_set_range(5);
    c.d0 = 2;
    regs[0xD1] = 0;
    CHECK(scope_set_ilv(&c) && regs[0xD0] == 0x14 && regs[0xD1] == 1, "d0: D0 %04X D1 %04X", regs[0xD0], regs[0xD1]);
    c.d0 = -2;
    CHECK(scope_set_ilv(&c) && regs[0xD0] == 0x10, "d0 -2: %04X", regs[0xD0]);

    struct ilv_cal bad = c;
    bad.r[3].d5a = 100;
    uint16_t b3 = regs[0xB3];
    CHECK(!scope_set_ilv(&bad) && regs[0xB3] == b3 && scope_ilv()->r[3].d5a == 0, "an invalid record is refused");

    // Zero trims: DAC units added to the position DAC (50 for CH1, 51 for CH2) of the channel's own range
    scope_set_range(6);
    scope_set_range_ch(2, 3);
    memset(&c, 0, sizeof c);
    scope_set_ilv(&c);
    uint16_t dac1 = regs[0x50], dac2 = regs[0x51];
    c.r[6].zero[0] = -14;
    c.r[3].zero[1] = 20;
    regs[0x50] = regs[0x51] = 0;
    CHECK(scope_set_ilv(&c), "zero trims accepted");
    CHECK(regs[0x50] == (uint16_t)(dac1 - 14) && regs[0x51] == (uint16_t)(dac2 + 20), "50 %04X 51 %04X from %04X %04X",
          regs[0x50], regs[0x51], dac1, dac2);
    c.r[2].zero[0] = 99;  // another range: nothing is rewritten now
    regs[0x50] = regs[0x51] = 0;
    scope_set_ilv(&c);
    CHECK(regs[0x50] == 0 && regs[0x51] == 0, "a trim for another range leaves the DACs");
    scope_set_range(2);  // and it applies when that range is chosen
    CHECK(regs[0x50] != 0, "the new range writes its DAC");
    uint16_t with = regs[0x50];
    c.r[2].zero[0] = 0;
    scope_set_ilv(&c);
    CHECK(regs[0x50] == (uint16_t)(with - 99), "50 follows the trim, %04X from %04X", regs[0x50], with);
    scope_set_pos(1, 0);
    CHECK(regs[0x50] == (uint16_t)(with - 99), "the position keeps the trim");
    CHECK(scope_dac_per_count(1, 0) > 1.8f && scope_dac_per_count(1, 0) < 1.9f && scope_dac_per_count(2, 9) > 37.0f &&
              scope_dac_per_count(1, 10) == 0,
          "DAC units a count (fallback values): %f %f", scope_dac_per_count(1, 0), scope_dac_per_count(2, 9));
    memset(&c, 0, sizeof c);
    scope_set_ilv(&c);

    // The unit tag: set trims carry this unit's tag (from its calibration record), zero trims none; another unit's
    // are refused; untagged ones (set by hand before the tag existed) are accepted and tagged
    uint32_t tag = scope_unit_tag();
    CHECK(tag != 0 && tag <= 0xFFFFFF, "tag %06X", tag);
    CHECK(scope_ilv()->unit[0] == 0 && scope_ilv()->unit[1] == 0 && scope_ilv()->unit[2] == 0, "no trims, no tag");
    c.r[4].d5a = 7;
    CHECK(scope_set_ilv(&c), "untagged trims accepted");
    uint32_t got = (uint32_t)scope_ilv()->unit[0] | (uint32_t)scope_ilv()->unit[1] << 8 | (uint32_t)scope_ilv()->unit[2] << 16;
    CHECK(got == tag && !scope_ilv_foreign(scope_ilv()), "and tagged with this unit: %06X", got);
    struct ilv_cal other = *scope_ilv();
    other.unit[0] ^= 0x55;
    CHECK(scope_ilv_foreign(&other) && !scope_set_ilv(&other) && scope_ilv()->r[4].d5a == 7 && scope_ilv()->unit[0] == (uint8_t)tag,
          "trims of another unit are refused and change nothing");
    other.r[4].d5a = 0;
    CHECK(!scope_ilv_foreign(&other), "all-zero trims pass whatever the tag");
    memset(&c, 0, sizeof c);
    scope_set_ilv(&c);
    CHECK(scope_ilv()->unit[0] == 0 && scope_ilv()->unit[1] == 0 && scope_ilv()->unit[2] == 0, "back to zero: the tag goes");
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
