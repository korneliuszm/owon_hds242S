// A bench build's group mask (CMakeLists.txt BENCH_GROUPS, docs/gateware-bench.md stages 3-5) on our gateware's
// Verilated core: built with BENCH_GROUPS, scope_hw_fh.c and gen.c open no other group, and with the attenuator's group
// shut FE_ATT is never written, through main.c's boot order, range changes on both channels and the generator, whose
// output reads off when its group can't open.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "gen.h"
#include "gw_model.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"

uint8_t rec_image[0x674];  // zeroed: scope.c's and gen.c's fallbacks
static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static unsigned n_att, n_open;
static uint16_t opened;  // every bit an OPEN write asked for

uint16_t fpga_read(uint8_t index) { return gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    n_att += index == 0x60;
    if (index == 0x0D) {
        n_open++;
        opened |= value;
    }
    gw_write(index, value);
}
uint32_t board_millis(void) { return gw_millis(); }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) {
    if (!getenv("GW_DEBUG")) return;
    va_list ap;
    va_start(ap, fmt);
    printf("  log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

static void run_ms(unsigned ms) {
    uint64_t end = gw_time_ns() + (uint64_t)ms * gw_ms_ns();
    while (gw_time_ns() < end) scope_poll();
}

int main(void) {
    const uint16_t mask = BENCH_GROUPS & 0x1E;
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    sc.ch1.range = 6, sc.ch1.uv = 1000000;  // the compiled defaults, then the stored ranges (main.c): CH1 500 mV moves its line
    sc.ch2.range = 3, sc.ch2.uv = 100000;
    scope_init();
    gen_set_group(scope_gen_group());
    gen_init();
    scope_set_range_ch(1, 5);
    scope_set_range_ch(2, 4);
    scope_settled();
    printf("BENCH_GROUPS %02X: OPEN %02X after boot\n", mask, fpga_read(0x0D));
    CHECK(fpga_read(0x0D) == mask);  // read back as {open[4:1], 0}; the panel needs no bit
    for (int ch = 1; ch <= 2; ch++) {
        for (int r = 4; r <= 7; r++) {
            scope_set_range_ch(ch, r);
            run_ms(5);
        }
        scope_set_range_ch(ch, 4);
    }
    scope_set_range_ch(1, 5);
    run_ms(250);
    gen_output(true);
    CHECK(fpga_read(0x0D) == mask);
    CHECK(gen_is_on() == ((mask & 0x10) != 0));  // a group that can't open: the output reported off
    CHECK(scope_can_selfcal() == ((mask & 0x0E) == 0x0E));  // it goes through every range: the attenuators too
    gen_output(false);
    CHECK(!gen_is_on());
    struct gw_pins p;
    gw_get_pins(&p);
    CHECK(p.gen_off && p.dac == 0x2000);       // E6: stock's off, with the group open or shut
    CHECK(fpga_read(0x56) == 0x1B0B && fpga_read(0x57) == 0x1B0B);  // and 0 V either way
    printf("FE_ATT writes %u, lines %u, OPEN writes %u asking %02X, bus errors %u\n", n_att, p.fe_att, n_open, opened,
           gw_bus_errors());
    CHECK((opened & ~mask) == 0);
    CHECK(!(mask & 0x08) ? n_att == 0 && p.fe_att == 0 : n_att > 0 && p.fe_att == 1);
    CHECK(gw_bus_errors() == 0);
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
