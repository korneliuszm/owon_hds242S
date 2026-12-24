// gen.c with the host's table (SOUR:ARB:DATA): Arb plays it at rate / points on the DDS, the library shape comes back
// with SOUR:ARB:WAVE, other shapes keep their frequency, and the rate is the table's own. Real gen.c on a fake FPGA.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gen.h"
#include "genuser.h"

uint8_t rec_image[0x674];  // zeroed: gen.c takes its fallback levels
static uint16_t regs[256];  // 84: the last table entry written

void fpga_write(uint8_t index, uint16_t value) { regs[index] = value; }
uint16_t fpga_read(uint8_t index) { return regs[index]; }
uint32_t board_millis(void) { return 0; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

static int fails;
#define CHECK(c, ...)                      \
    do {                                   \
        if (!(c)) {                        \
            printf("FAIL %d: ", __LINE__); \
            printf(__VA_ARGS__);           \
            printf("\n");                  \
            fails++;                       \
        }                                  \
    } while (0)

static unsigned long long r48(uint8_t r) {
    return regs[r] | (unsigned long long)regs[r + 1] << 16 | (unsigned long long)regs[r + 2] << 32;
}
static unsigned long long dds(double hz) { return (unsigned long long)(hz * 2251799.8136852480 + 0.5); }

static void upload(unsigned n, unsigned last) {
    static uint8_t b[2048];
    for (unsigned i = 0; i < n; i++) {
        unsigned c = i + 1 == n ? last : (i * 4095) / n;
        b[2 * i] = (uint8_t)c;
        b[2 * i + 1] = (uint8_t)(c >> 8);
    }
    static const int owner = 1;
    CHECK(genuser_begin(&owner, 2 * n) == 0, "begin");
    genuser_data(&owner, b, 2 * n);
    CHECK(genuser_end(&owner) == 0, "end");
    gen_user_loaded();
}

int main(void) {
    gen_init();
    CHECK(!gen_set_user() && !gen_user(), "User refused while no table is loaded");
    CHECK(gen_srate() == 1024000, "OpenOSC's default rate");
    CHECK(gen_set_freq(5000) && gen_set_arb(6) && gen_load(GEN_ARB, false), "a library shape at 5 kHz");
    CHECK(r48(0x80) == dds(5000) && regs[0x8B] == 0, "library: its frequency on the table engine");

    // a table taken while Arb plays: it plays at once, at rate / points, the frequency setting kept
    upload(1024, 4095);
    CHECK(gen_user() && gen_shape_now() == GEN_ARB, "User selected by the upload");
    CHECK(r48(0x80) == dds(1000.0) && regs[0x8B] == 0, "1024 points at 1.024 MS/s repeat at 1 kHz, got %llX", r48(0x80));
    CHECK(regs[0x84] == 0x3FFF, "the table's last entry is the last code, got %X", regs[0x84]);
    CHECK(gen_freq() == 5000 && gen_out_freq() == 1000.0, "gen_freq kept, the output at 1 kHz");

    CHECK(gen_set_srate(20e6) && r48(0x80) == dds(20e6 / 1024), "20 MS/s");
    CHECK(!gen_set_srate(20e6 + 1) && !gen_set_srate(0) && !gen_set_srate(2.5) && gen_srate() == 20000000, "limits");
    CHECK(gen_set_out_freq(250) && gen_srate() == 256000 && r48(0x80) == dds(250), "SOUR:FREQ sets the rate");
    CHECK(!gen_set_out_freq(1e6) && gen_srate() == 256000, "1 MHz x 1024 points is past 20 MS/s");
    CHECK(gen_freq() == 5000, "the shapes' frequency untouched");

    // another shape and back: the table plays again; the library shape by its name
    CHECK(gen_select_shape(GEN_SINE) && r48(0x80) == dds(5000), "sine at its 5 kHz");
    CHECK(gen_set_srate(2048000) && r48(0x80) == dds(5000), "the rate waits while another shape plays");
    CHECK(gen_set_out_freq(4000) && gen_freq() == 4000 && gen_srate() == 2048000, "SOUR:FREQ is the shape's there");
    CHECK(gen_select_shape(GEN_ARB) && r48(0x80) == dds(2000) && gen_out_freq() == 2000, "back to the table");
    CHECK(gen_set_arb(3) && !gen_user() && r48(0x80) == dds(4000), "a library shape again");
    CHECK(gen_set_user() && gen_user() && r48(0x80) == dds(2000), "User again: the table is kept");

    // a new table while another shape plays: kept for Arb, nothing written now
    CHECK(gen_select_shape(GEN_RAMP), "ramp");
    unsigned long long ramp_step = r48(0x80);
    upload(2, 0);
    CHECK(r48(0x80) == ramp_step && regs[0x8B] == 2, "the ramp plays on");
    CHECK(gen_select_shape(GEN_ARB) && r48(0x80) == dds(1024000.0) && regs[0x84] == 0, "2 points at 2.048 MS/s");
    CHECK(gen_shape(GEN_ARB) && gen_is_on(), "output on");
    gen_output(false);
    CHECK(!gen_is_on(), "output off");

    // The UART source plays at its own repeat rate; the next shape gets the user's frequency back (session 4)
    CHECK(gen_set_freq(1000) && gen_uart("FreeHDS 4", 9600) && r48(0x80) == dds(9600.0 / 102), "UART at 9600 / 102 bits");
    CHECK(gen_freq() == 1000, "settings keep the user's frequency, not the UART's");
    CHECK(gen_set_freq(2000) && r48(0x80) == dds(9600.0 / 102) && gen_set_freq(1000), "SOUR:FREQ leaves the UART's rate alone");
    CHECK(gen_select_shape(GEN_TRI) && gen_freq() == 1000 && r48(0x80) == dds(1000), "the triangle at its 1 kHz again");
    gen_output(false);

    // A model without the generator (no S): the output never goes on
    memcpy(rec_image + 0x3C, "HDS242_1", 9);
    gen_init();
    CHECK(!gen_present() && gen_shape(GEN_SINE) && !gen_is_on() && regs[0x90] == 0 && regs[0xB8] == 1, "no output without a generator");
    printf(fails ? "test_gen_user: %d failures\n" : "test_gen_user: all passed\n", fails);
    return fails ? 1 : 0;
}
