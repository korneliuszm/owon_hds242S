// The trigger level in the settings record (settings_level.c): every level the scope accepts round-trips at every
// probe factor and range, past 10 V included, and records written before (mV) still load. On scope.c with a fake FPGA.
#include <stdarg.h>
#include <stdio.h>

#include "scope.h"
#include "settings_level.h"

uint8_t rec_image[0x674];
void fpga_write(uint8_t index, uint16_t value) { (void)index; (void)value; }
uint16_t fpga_read(uint8_t index) { return index == 0x3B || index == 0x4E ? 1 : 0; }
uint32_t board_millis(void) {
    static uint32_t t;
    return t++;
}
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

static int failures, checks;
#define CHECK(cond, ...)                           \
    do {                                           \
        checks++;                                  \
        if (!(cond)) {                             \
            failures++;                            \
            printf("%s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                   \
            printf("\n");                          \
        }                                          \
    } while (0)

static long tip_vdiv(void) {
    struct scope_channel c;
    scope_channel(1, &c);
    return (long)scope_range_mv(c.range) * c.probe;
}

int main(void) {
    scope_init();
    {  // the default probe: 10X on both channels at boot (owner, 2026-11-30)
        struct scope_channel c1, c2;
        scope_channel(1, &c1);
        scope_channel(2, &c2);
        CHECK(c1.probe == 10 && c2.probe == 10 && SCOPE_PROBE_DEFAULT == 10, "default probes %d %d", c1.probe, c2.probe);
    }
    static const int probes[] = {1, 10, 100, 1000};
    for (unsigned pi = 0; pi < 4; pi++) {
        scope_set_probe(1, probes[pi]);
        for (int r = 0; r < 10; r++) {
            scope_set_range_ch(1, r);
            scope_set_pos(1, 0);
            for (int n = -100; n <= 100; n += 7) {
                // a level asked at the tip, as the editor or SCPI would: n counts of the tip's V/div
                scope_set_trigger_uv((int64_t)n * tip_vdiv() * 1000 / 25);
                struct scope_trigger t;
                scope_trigger(&t);
                int16_t v = settings_level_pack(t.level_uv, tip_vdiv());
                CHECK(settings_level_valid(v), "probe %d range %d counts %d: %d is not valid", probes[pi], r, n, v);
                CHECK(settings_level_unpack(v, tip_vdiv()) == t.level_uv, "probe %d range %d counts %d: %lld back as %lld uV",
                      probes[pi], r, n, (long long)t.level_uv, (long long)settings_level_unpack(v, tip_vdiv()));
            }
        }
    }
    // The case that broke the record: 40 V at 10 V/div and 100X is 4 kV at the tip
    scope_set_range_ch(1, 9);
    scope_set_trigger_uv(4000000000LL);
    struct scope_trigger t;
    scope_trigger(&t);
    CHECK(t.level_mv > 32767 || t.level_uv > 2000000000LL, "4 kV at the tip: %lld uV", (long long)t.level_uv);
    int16_t v = settings_level_pack(t.level_uv, tip_vdiv());
    CHECK(settings_level_valid(v) && settings_level_unpack(v, tip_vdiv()) == t.level_uv, "4 kV round trip (%d)", v);
    // 1000X: 10 V/div is 10 kV/div, the level 4 div = 40 kV at the tip (4e10 uV, past 32 bits)
    scope_set_probe(1, 1000);
    scope_set_trigger_uv(40000000000LL);
    scope_trigger(&t);
    CHECK(t.level_uv == 40000000000LL && t.level_mv == 40000000, "40 kV at the tip: %lld uV", (long long)t.level_uv);
    v = settings_level_pack(t.level_uv, tip_vdiv());
    CHECK(settings_level_valid(v) && settings_level_unpack(v, tip_vdiv()) == t.level_uv, "40 kV round trip (%d)", v);
    scope_set_trigger_uv(-50000000000LL);  // past the screen: clamped to -4 div
    scope_trigger(&t);
    CHECK(t.level_uv == -40000000000LL, "clamped to -40 kV: %lld", (long long)t.level_uv);
    // Older records: whole mV, within +-10 V
    CHECK(settings_level_valid(480) && settings_level_valid(-10000) && settings_level_valid(10000), "old values valid");
    CHECK(!settings_level_valid(10001) && !settings_level_valid(-10001) && !settings_level_valid(SL_ZERO + 101) &&
              !settings_level_valid(SL_ZERO - 101) && !settings_level_valid(-32768),
          "out of range values refused");
    CHECK(settings_level_unpack(480, 1000) == 480000 && settings_level_unpack(-250, 5000) == -250000, "old mV load");
    CHECK(settings_level_pack(480000, 1000) == SL_ZERO + 12 && settings_level_unpack(SL_ZERO + 12, 1000) == 480000,
          "480 mV at 1 V/div is 12 counts");
    CHECK(settings_level_pack(2800, 10) == SL_ZERO + 7, "2.80 mV at 10 mV/div is 7 counts");
    printf("settings level: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
