// gen.c's square: stock's engine below 10 kHz, the pulse table at 50 % on the DDS from there up (exact frequency),
// switching both ways on a frequency change; the pulse keeps its own duty. Real gen.c on a fake FPGA.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gen.h"

uint8_t rec_image[0x674];  // zeroed: gen.c takes its fallback levels
static uint16_t regs[256];

void fpga_write(uint8_t index, uint16_t value) { regs[index] = value; }
uint16_t fpga_read(uint8_t index) { return regs[index]; }
uint32_t board_millis(void) { return 0; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

static int fails;
#define CHECK(c, ...)                         \
    do {                                      \
        if (!(c)) {                           \
            printf("FAIL %d: ", __LINE__);    \
            printf(__VA_ARGS__);              \
            printf("\n");                     \
            fails++;                          \
        }                                     \
    } while (0)

static unsigned long long r48(uint8_t r) {
    return regs[r] | (unsigned long long)regs[r + 1] << 16 | (unsigned long long)regs[r + 2] << 32;
}

static unsigned long long dds(double hz) { return (unsigned long long)(hz * 2251799.8136852480 + 0.5); }

int main(void) {
    gen_init();
    CHECK(gen_set_freq(1000), "1 kHz");
    CHECK(gen_load(GEN_SQUARE, false), "load square");
    CHECK(regs[0x8B] == 1, "1 kHz: square engine, got %u", regs[0x8B]);
    CHECK(r48(0x85) == 0xF41A && r48(0x88) == 0xF41A, "1 kHz: stock's half period F41A, got %llX", r48(0x85));
    CHECK(r48(0x80) == 0x0E38E38E38E3ULL, "1 kHz: the engine's fixed step, got %llX", r48(0x80));

    CHECK(gen_set_freq(9999), "9999 Hz");
    CHECK(regs[0x8B] == 1, "9999 Hz: still the square engine, got %u", regs[0x8B]);

    CHECK(gen_set_freq(10e3), "10 kHz");
    CHECK(regs[0x8B] == 3, "10 kHz: pulse engine, got %u", regs[0x8B]);
    CHECK(r48(0x80) == dds(10e3), "10 kHz: DDS step, got %llX", r48(0x80));

    CHECK(gen_set_freq(5e6), "5 MHz");
    CHECK(regs[0x8B] == 3 && r48(0x80) == dds(5e6), "5 MHz: pulse engine at the exact step");
    CHECK(gen_shape_now() == GEN_SQUARE, "still reported as square");

    CHECK(gen_set_duty(25), "duty 25 while square");
    CHECK(gen_duty() == 25 && regs[0x8B] == 3, "the pulse's duty is kept, square unchanged");

    CHECK(gen_set_freq(10e6) && regs[0x8B] == 3 && r48(0x80) == dds(10e6), "10 MHz: the square's limit");
    CHECK(!gen_set_freq(10.001e6), "past 10 MHz refused");

    CHECK(gen_set_freq(100), "back to 100 Hz");
    CHECK(regs[0x8B] == 1 && r48(0x80) == 0x0E38E38E38E3ULL, "100 Hz: back on the square engine");
    CHECK(r48(0x85) == 625000 - 10, "100 Hz: half period, got %llu", r48(0x85));

    CHECK(gen_load(GEN_PULSE, false) && regs[0x8B] == 3, "pulse at 100 Hz: pulse engine");
    CHECK(gen_freq_max(GEN_PULSE) == 10e6 && gen_freq_max(GEN_RAMP) == 1e6, "pulse 10 MHz, ramp 1 MHz");
    // The triangle: the ramp engine, its own 50 %; the ramp keeps its symmetry
    CHECK(gen_set_symmetry(80) && gen_load(GEN_TRI, false) && regs[0x8B] == 2, "triangle: ramp engine");
    CHECK(gen_shape_now() == GEN_TRI && gen_symmetry() == 80 && gen_freq_max(GEN_TRI) == 1e6, "symmetry kept, 1 MHz");
    CHECK(gen_set_symmetry(10) && gen_shape_now() == GEN_TRI, "a symmetry set meanwhile is the ramp's");
    CHECK(gen_load(GEN_RAMP, false) && regs[0x8B] == 2 && gen_shape_now() == GEN_RAMP && gen_symmetry() == 10, "ramp again");
    CHECK(gen_load(GEN_SINE, false) && regs[0x8B] == 0, "sine: table engine");
    CHECK(gen_set_freq(1e6) && regs[0x8B] == 0, "sine frequency change leaves the engine alone");

    printf(fails ? "%d failures\n" : "gen square: all checks passed\n", fails);
    return fails != 0;
}
