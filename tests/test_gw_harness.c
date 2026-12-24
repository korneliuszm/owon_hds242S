// Our gateware's core in the Verilator harness (gateware/sim/host/gw_model.h), driven by the firmware's fpga_read and
// fpga_write: ready after reset, IDs, version and build, scratch, the lock, display registers, the ADC's bytes, a
// frame on the panel, and scope_hw.c's choice on what the model answers. Skipped without Verilator (gw_model.cmake).
// The scope on it, through scope.h: test_gw_scope.c.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "gw_model.h"
#include "scope_hw.h"

static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

uint8_t rec_image[0x674];  // zeroed: scope.c's fallbacks (linked, not run here)
static bool logged_ours;

uint16_t fpga_read(uint8_t index) { return gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) { gw_write(index, value); }
uint32_t board_millis(void) { return gw_millis(); }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { logged_ours = logged_ours || strstr(fmt, "FreeHDS gateware") != NULL; }

// fpga.c's fpga_wait_ready, which can't be built here (it sets up the EXMC too)
static bool wait_ready(uint32_t timeout_ms) {
    uint32_t start = board_millis();
    while (fpga_read(FPGA_READY) != 1U) {
        board_watchdog_feed();
        if (board_millis() - start > timeout_ms) return false;
    }
    return true;
}

static void adc_bytes(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    (void)clock;
    *s = (struct gw_adc){.a_rise = 0x12, .a_fall = 0x56, .b_rise = 0x34, .b_fall = 0x78};
}

static uint16_t pixel_value(uint16_t v, const uint16_t *pal) { return v == 1 ? 0xFFFF : v < 3 ? 0 : pal[v - 3]; }

// A frame in stock's order (bits 7:4 the leftmost pixel, then 3:0, 15:12, 11:8) and what the panel must show
static void frame_check(void) {
    static const uint16_t pal[13] = {0x3A0C, 0x10A3, 0xFF20, 0x6E3E, 0x07E0, 0xCE9B, 0xF8E0,
                                     0x4A69, 0x2187, 0x7431, 0xFBE4, 0x17DE, 0xB9F7};
    for (unsigned i = 0; i < 13; i++) fpga_write((uint8_t)(0xC0 + i), pal[i]);
    fpga_write(0x02, 1);  // LCD_WRITE: the gate open, from the first word
    for (unsigned w = 0; w < 19200; w++) {
        unsigned y = w / 80, x = w % 80 * 4;
        uint16_t v[4];
        for (unsigned k = 0; k < 4; k++) v[k] = (uint16_t)(1 + (x + k + y * 3) % 15);  // never 0: no hole
        fpga_write(0x01, (uint16_t)(v[0] << 4 | v[1] | v[2] << 12 | v[3] << 8));
    }
    CHECK(fpga_read(0x02) == (0x8000 | 19200));  // the gate, and every word taken
    fpga_write(0x02, 0);
    // two whole frames after the last word, the second one timed: 375 x 264 pixels of 19 clocks
    uint32_t seen = gw_panel_frames();
    uint64_t end = gw_clocks() + 10000000U, at = 0;
    while (gw_panel_frames() < seen + 3 && gw_clocks() < end) {
        gw_run_us(20);
        if (!at && gw_panel_frames() == seen + 2) at = gw_clocks();
    }
    uint64_t frame = gw_clocks() - at;
    CHECK(gw_panel_frames() == seen + 3 && frame > 1881000 - 2600 && frame < 1881000 + 2600);
    if (!gw_panel_frames()) return;
    const uint16_t *px = gw_panel_frame();
    unsigned wrong = 0;
    for (unsigned y = 0; y < 240; y++)
        for (unsigned x = 0; x < 320; x++)
            wrong += px[y * 320 + x] != pixel_value((uint16_t)(1 + (x + y * 3) % 15), pal);
    CHECK(wrong == 0);
}

// Captures by the registers alone (acquire.v), no trigger in a level that never moves
static void captures(void) {
    static const uint16_t setup[][2] = {{0x12, 1}, {0x13, 0}, {0x14, 0}, {0x15, 16}, {0x16, 20000}, {0x17, 0}, {0x1C, 0}, {0x1D, 0}};
    for (unsigned i = 0; i < sizeof setup / sizeof setup[0]; i++) fpga_write((uint8_t)setup[i][0], setup[i][1]);
    // Auto (mode bit 4) triggers once ACQ_WAIT's clocks are over, not before
    fpga_write(0x11, 0x11);
    uint64_t c0 = gw_clocks();
    fpga_write(0x10, 1);
    while (!(fpga_read(0x1A) & 8) && gw_clocks() < c0 + 100000) {}
    uint64_t took = gw_clocks() - c0;
    printf("Auto triggers %llu clocks after the start, set to 20000\n", (unsigned long long)took);
    CHECK(took > 20000 && took < 20150);
    // A Stop ends captures that follow by themselves at each clock of one, also while a complete one's last words are
    // still to be written: high resolution of both channels has the most
    fpga_write(0x16, 100);
    fpga_write(0x11, 0xB0);
    unsigned on = 0, taken = 0;
    for (unsigned k = 0; k < 200; k++) {
        uint16_t n0 = fpga_read(0x19);
        fpga_write(0x10, 1);
        gw_run_clocks(600 + k);
        fpga_write(0x10, 2);
        gw_run_clocks(40);  // the last one's place
        uint16_t n = fpga_read(0x19);
        gw_run_clocks(600);
        on += fpga_read(0x19) != n;
        taken += (uint16_t)(n - n0) >= 2;
    }
    printf("200 stops at successive clocks: captures went on after %u\n", on);
    CHECK(on == 0 && taken == 200);
}

int main(void) {
    if (!gw_open(NULL)) return 1;
    CHECK(fpga_read(FPGA_READY) == 0);  // fh_top's reset: 0.5 ms after the PLL locks
    CHECK(wait_ready(10));
    CHECK(gw_time_ns() >= 524000 && gw_time_ns() < 530000);

    CHECK(fpga_read(0x00) == 0x4648);  // ID0 "FH"
    CHECK(fpga_read(0x04) == 0x4453);  // ID1 "DS"
    CHECK(fpga_read(0x05) == 0x0001);  // VERSION
    CHECK(fpga_read(0x06) == (GW_BUILD_ID & 0xFFFF) && fpga_read(0x07) == GW_BUILD_ID >> 16);
    CHECK(fpga_read(0x08) == 1);       // STATUS: the PLL locked, the lock closed
    CHECK(fpga_read(0x0A) == 0x000D);  // REBOOT_ADDR: the golden image
    CHECK(fpga_read(0xFF) == 0);       // an index of nobody's

    CHECK(fpga_read(0x09) == 0);  // SCRATCH, reset to 0, holds what it is given
    static const uint16_t scratch[] = {0xA55A, 0x5AA5, 0xFFFF, 0x0001, 0x8000, 0x1234};
    for (unsigned i = 0; i < sizeof scratch / sizeof scratch[0]; i++) {
        fpga_write(0x09, scratch[i]);
        CHECK(fpga_read(0x09) == scratch[i]);
    }

    // The lock: OPEN refused while locked; the key of VERSION 1 opens; any other key closes all again
    struct gw_pins pins;
    fpga_write(0x0D, 0x001E);
    CHECK(fpga_read(0x0C) == 0 && fpga_read(0x0D) == 0);
    fpga_write(0x0C, 0x5A01);
    CHECK(fpga_read(0x0C) == 1 && fpga_read(0x08) == 3);
    fpga_write(0x0D, 0x0010);  // the generator's group
    CHECK(fpga_read(0x0D) == 0x0010);
    gw_get_pins(&pins);
    CHECK(pins.gen_off && pins.dac == 0x2000);  // GEN_OFF's reset 1 on E6; the DAC at mid-scale
    fpga_write(0xB8, 0);
    gw_run_clocks(4);
    gw_get_pins(&pins);
    CHECK(!pins.gen_off);
    fpga_write(0x0C, 0x5A02);
    CHECK(fpga_read(0x0C) == 0 && fpga_read(0x0D) == 0);
    gw_get_pins(&pins);
    CHECK(pins.gen_off);  // shut: stock's off

    // Display registers, open without the key: palette, backlight, layers
    fpga_write(0xC5, 0xF81F);
    CHECK(fpga_read(0xC5) == 0xF81F);
    fpga_write(0xAD, 500);
    CHECK(fpga_read(0xAD) == 500);
    CHECK(fpga_read(0x03) == 1);

    // The meter's lines, locked as meter.c leaves us: its METER values (boot, U15 on, patterns, U15 off), bit 1 on T14
    gw_get_pins(&pins);
    CHECK(fpga_read(FPGA_METER) == 0 && !(pins.meter & 2U));
    static const uint16_t aa[] = {0, 1, 3, 1, 0, 2, 3, 2, 0};
    for (unsigned i = 0; i < sizeof aa / sizeof aa[0]; i++) {
        fpga_write(FPGA_METER, aa[i]);
        CHECK(fpga_read(FPGA_METER) == aa[i]);  // the write is in by the read's end: then the line
        gw_get_pins(&pins);
        CHECK((pins.meter >> 1 & 1U) == aa[i] >> 1);
    }
    // T13: low while bit 0 is 0; with it, 1,204 clocks high in every 2,315
    for (unsigned on = 0; on < 2; on++) {
        fpga_write(FPGA_METER, (uint16_t)on);
        gw_run_clocks(4);
        unsigned high = 0, edges = 0;
        gw_get_pins(&pins);
        bool was = pins.meter & 1U;
        for (unsigned i = 0; i < 2 * 2315; i++) {
            gw_run_clocks(1);
            gw_get_pins(&pins);
            high += pins.meter & 1U;
            edges += (bool)(pins.meter & 1U) != was;
            was = pins.meter & 1U;
        }
        CHECK(high == on * 2 * 1204 && (on ? edges >= 3 && edges <= 4 : edges == 0));
    }
    fpga_write(FPGA_METER, 0);

    // The ADC's bytes from the harness: ADC_LIVE is {B, A} as the rising edge took them; offset binary flips bit 7
    gw_adc_source(adc_bytes, NULL);
    gw_run_clocks(4);
    CHECK(fpga_read(0x52) == 0x3412);
    fpga_write(0x51, 1);
    CHECK(fpga_read(0x52) == 0xB492);
    fpga_write(0x51, 0);
    gw_adc_source(NULL, NULL);

    // The bus's cost in model time: fpga.c's 158.4 ns a read and 140.7 ns a write, at 8 ns a clock
    uint64_t c0 = gw_clocks();
    for (unsigned i = 0; i < 1000; i++) (void)fpga_read(0x00);
    CHECK(gw_clocks() - c0 >= 19790 && gw_clocks() - c0 <= 19810);
    c0 = gw_clocks();
    for (unsigned i = 0; i < 1000; i++) fpga_write(0x09, (uint16_t)i);
    CHECK(gw_clocks() - c0 >= 17580 && gw_clocks() - c0 <= 17600);

    frame_check();

    // Two times the quick model shortens, so checked here on the design's own: the attenuators' rest since configuration,
    // 100 ms, and the counters' millisecond, by their gates of 1 ms meanwhile (MEAS word 64 counts them)
    fpga_write(0x0C, 0x5A01);
    fpga_write(0x0D, 0x0008);
    fpga_write(0x60, 0x0101);
    fpga_write(0x96, 1);
    fpga_write(0x92, 64);
    uint16_t gates = fpga_read(0x93);
    c0 = gw_clocks();
    do {
        gw_run_clocks(100);
        gw_get_pins(&pins);
    } while (!pins.fe_att && gw_clocks() < 13000000);
    CHECK(pins.fe_att == 1 && gw_clocks() >= 12500000 && gw_clocks() < 12500200);
    fpga_write(0x92, 64);
    gates = (uint16_t)(fpga_read(0x93) - gates);
    double ms = (double)(gw_clocks() - c0) / 125000;
    printf("the attenuator %.3f ms after configuration; %u gates in %.2f ms\n", (double)gw_time_ns() / 1e6, gates, ms);
    CHECK(gates > 40 && fabs(gates - ms) <= 1.5);

    captures();

    // scope_hw.c on what the model answers: ours told by ID0, ID1 and READY, our backend chosen and said so
    CHECK(scope_hw_read_ours());
    scope_hw_choose();
    CHECK(scope_hw == &scope_hw_fh && logged_ours);

    CHECK(gw_bus_errors() == 0);
    printf("%llu clocks (%.2f ms model time)\n", (unsigned long long)gw_clocks(), (double)gw_time_ns() / 1e6);
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
