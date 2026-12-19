// genuser.c: the host's arbitrary table (SOUR:ARB:DATA): its limits and errors as OpenOSC's docs/AWG.md, one owner at
// a time, the old table kept on any failure, and the DDS table it fills (step and hold, 0-4095 to 14 bits).
#include <stdio.h>
#include <string.h>

#include "genuser.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static const int A = 1, B = 2;  // two owners (USB links)

// N codes as the block's little-endian int16 bytes, given in pieces of STEP bytes
static int load(const void *owner, const unsigned *codes, unsigned n, unsigned step) {
    static uint8_t b[2 * 2048];
    for (unsigned i = 0; i < n; i++) {
        b[2 * i] = (uint8_t)codes[i];
        b[2 * i + 1] = (uint8_t)(codes[i] >> 8);
    }
    int e = genuser_begin(owner, 2 * n);
    if (e) return e;
    for (unsigned at = 0; at < 2 * n; at += step) genuser_data(owner, b + at, 2 * n - at < step ? 2 * n - at : step);
    return genuser_end(owner);
}

int main(void) {
    CHECK(genuser_points() == 0 && genuser_codes() == NULL && genuser_source() == GENUSER_NONE);

    // the announced length: even, 2-1024 points (-223)
    CHECK(genuser_begin(&A, 3) == -223 && genuser_begin(&A, 2) == -223 && genuser_begin(&A, 0) == -223);
    CHECK(genuser_begin(&A, 2050) == -223);
    CHECK(genuser_begin(&A, 4) == 0);
    genuser_abort(&A);
    CHECK(genuser_begin(&A, 2048) == 0);
    genuser_abort(&A);

    // a ramp of 20 points, in odd pieces (a code split across two)
    unsigned ramp[20];
    for (unsigned i = 0; i < 20; i++) ramp[i] = (i * 4095 + 9) / 19;
    CHECK(load(&A, ramp, 20, 3) == 0);
    uint32_t rev = genuser_revision();
    CHECK(genuser_points() == 20 && genuser_source() == GENUSER_REMOTE);
    for (unsigned i = 0; i < 20; i++) CHECK(genuser_codes()[i] == ramp[i]);
    CHECK(genuser_codes()[19] == 4095);

    // a code above 4095 or negative (int16) is -222, and the ramp stays
    unsigned bad[4] = {0, 4096, 1, 2}, neg[4] = {0, 0xFFFF, 1, 2};
    CHECK(load(&A, bad, 4, 8) == -222 && load(&B, neg, 4, 1) == -222);
    CHECK(genuser_points() == 20 && genuser_codes()[5] == ramp[5] && genuser_revision() == rev);

    // one owner at a time: the other is -200 until the first ends or is cut short; the cut leaves the ramp
    unsigned two[2] = {100, 200};
    CHECK(genuser_begin(&A, 4) == 0 && genuser_begin(&B, 4) == -200);
    genuser_data(&B, (const uint8_t *)"\x01\x00", 2);  // not B's: ignored
    CHECK(genuser_end(&B) == -200);
    genuser_abort(&A);
    CHECK(genuser_points() == 20 && load(&B, two, 2, 4) == 0 && genuser_points() == 2);
    CHECK(genuser_codes()[0] == 100 && genuser_codes()[1] == 200 && genuser_revision() != rev);
    CHECK(genuser_begin(&A, 4) == 0);
    genuser_data(&A, (const uint8_t *)"\x05\x00", 2);
    CHECK(genuser_end(&A) == -161 && genuser_points() == 2);  // short (scpi_chan.c counts the block, so never there)

    // 1024 points, the most: each code holds 8 of the DDS table's 8192 entries
    static unsigned big[1024];
    for (unsigned i = 0; i < 1024; i++) big[i] = (i * 37) % 4096;
    CHECK(load(&A, big, 1024, 64) == 0 && genuser_points() == 1024);
    for (unsigned i = 0; i < GENUSER_TABLE_LEN; i++) {
        unsigned c = big[i / 8];
        if (genuser_entry(genuser_codes(), 1024, i) != (c * 0x3FFF + 2047) / 4095) {
            CHECK(0);
            break;
        }
    }

    // step and hold for a count that does not divide 8192: 3 codes, 2731/2731/2730 entries, in order
    const uint16_t c3[3] = {0, 4095, 2048};
    unsigned runs[3] = {0}, last = 0;
    for (unsigned i = 0; i < GENUSER_TABLE_LEN; i++) {
        uint16_t e = genuser_entry(c3, 3, i);
        unsigned k = e == 0 ? 0 : e == 0x3FFF ? 1 : 2;
        CHECK(k >= last);
        last = k;
        runs[k]++;
    }
    CHECK(runs[0] == 2731 && runs[1] == 2731 && runs[2] == 2730);
    CHECK(genuser_entry(c3, 3, 0) == 0 && genuser_entry(c3, 3, 2731) == 0x3FFF && genuser_entry(c3, 3, 8191) == 8194);

    // the rate: whole S/s, 1 to 20 MS/s
    CHECK(genuser_rate_ok(1) && genuser_rate_ok(1024000) && genuser_rate_ok(20e6));
    CHECK(!genuser_rate_ok(0) && !genuser_rate_ok(0.5) && !genuser_rate_ok(1.5) && !genuser_rate_ok(20e6 + 1));
    CHECK(!genuser_rate_ok(-5) && !genuser_rate_ok(5e9));

    printf(fails ? "test_genuser: %d failures\n" : "test_genuser: all passed\n", fails);
    return fails ? 1 : 0;
}
