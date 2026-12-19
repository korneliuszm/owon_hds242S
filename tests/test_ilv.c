// Host test of src/ilv.c: which trims are valid (the settings record keeps only valid ones).
#include <stdio.h>
#include <string.h>

#include "ilv.h"
#include "settings_log.h"

static int failures, checks;

#define CHECK(cond, msg)                                         \
    do {                                                         \
        checks++;                                                \
        if (!(cond)) {                                           \
            failures++;                                          \
            printf("%s:%d: %s\n", __FILE__, __LINE__, msg);      \
        }                                                        \
    } while (0)

// The record the settings keep: 48 bytes of other settings, then these trims (settings.c: 112 bytes)
struct record {
    uint8_t other[48];
    struct ilv_cal ilv;
};
_Static_assert(sizeof(struct record) == 112, "settings.c's record size");

#define BASE 0x0807B800U
static uint8_t mem[4096];
static bool fake_erase(uint32_t addr) {
    memset(mem + (addr - BASE), 0xFF, 2048);
    return true;
}
static bool fake_program(uint32_t addr, const void *data, size_t n) {
    for (size_t i = 0; i < n; i++) mem[addr - BASE + i] &= ((const uint8_t *)data)[i];
    return true;
}

static void test_record(void) {
    const struct slog_flash fl = {.mem = mem, .addr = BASE, .page = 2048, .erase = fake_erase, .program = fake_program};
    memset(mem, 0xFF, sizeof mem);
    struct record w, r;
    memset(&w, 0, sizeof w);
    w.ilv.r[0].zero[0] = -14;
    w.ilv.r[5].zero[1] = 3;
    w.ilv.r[9].zero[0] = ILV_ZERO_MAX;
    w.ilv.r[3].d5a = 12;
    w.ilv.r[2].db3 = -1;
    CHECK(ilv_valid(&w.ilv), "trims valid");
    CHECK(slog_write(&fl, 1, &w, sizeof w), "written");
    memset(&r, 0, sizeof r);
    CHECK(slog_read(&fl, 1, &r, sizeof r) && memcmp(&r, &w, sizeof r) == 0 && ilv_valid(&r.ilv), "the trims come back as saved");
    // a 48-byte record from before the trims: the trims read as zero, valid
    memset(mem, 0xFF, sizeof mem);
    memset(&w, 0x5A, 48);
    CHECK(slog_write(&fl, 1, &w, 48), "an old record written");
    memset(&r, 0, sizeof r);
    CHECK(!slog_read(&fl, 1, &r, sizeof r), "not read as the long one");
    CHECK(slog_read(&fl, 1, &r, 48) && ilv_is_zero(&r.ilv) && ilv_valid(&r.ilv), "read as its prefix: zero trims");
    // the thermocouple branch's 120-byte record (8 bytes after the trims): which length is newest decides how it is read
    memset(mem, 0xFF, sizeof mem);
    uint8_t long_rec[120];
    memset(long_rec, 0, sizeof long_rec);
    memset(long_rec + 48, 0, 64);
    long_rec[48 + 6 * 3 + 1] = 12;  // range 3's 5A
    memcpy(long_rec + 112, "TCCONFIG", 8);
    CHECK(slog_newest_len(&fl, 1) == 0, "nothing stored");
    CHECK(slog_write(&fl, 1, long_rec, sizeof long_rec) && slog_newest_len(&fl, 1) == 120 && slog_newest_len(&fl, 2) == 0,
          "the 120-byte record is the newest");
    uint8_t back[120];
    CHECK(slog_read(&fl, 1, back, 120) && memcmp(back, long_rec, 120) == 0 && ((struct record *)back)->ilv.r[3].d5a == 12, "read whole");
    CHECK(slog_write(&fl, 1, &w, 112) && slog_newest_len(&fl, 1) == 112, "a newer 112-byte record wins over the older longer one");
    // the layout the record keeps: db3, d5a, then the two zero trims, little-endian
    struct ilv_cal c;
    memset(&c, 0, sizeof c);
    c.r[1].db3 = 1;
    c.r[1].d5a = 2;
    c.r[1].zero[0] = 0x0304;
    c.r[1].zero[1] = 0x0506;
    const uint8_t *b = (const uint8_t *)&c + 6;
    CHECK(b[0] == 1 && b[1] == 2 && b[2] == 4 && b[3] == 3 && b[4] == 6 && b[5] == 5, "trim layout");
}

int main(void) {
    test_record();
    struct ilv_cal c;
    memset(&c, 0, sizeof c);
    CHECK(ilv_valid(&c) && ilv_is_zero(&c), "zero is valid and zero");
    c.r[2].db3 = ILV_DB3_MAX;
    CHECK(ilv_valid(&c) && !ilv_is_zero(&c), "at the limit");
    c.r[2].db3 = ILV_DB3_MAX + 1;
    CHECK(!ilv_valid(&c), "db3 past the limit");
    c.r[2].db3 = 0;
    c.r[ILV_RANGES - 1].d5a = -ILV_D5A_MAX;
    CHECK(ilv_valid(&c), "the last range at -24");
    c.r[ILV_RANGES - 1].d5a = -ILV_D5A_MAX - 1;
    CHECK(!ilv_valid(&c), "d5a past the limit, last range");
    c.r[ILV_RANGES - 1].d5a = 0;
    c.r[4].zero[1] = ILV_ZERO_MAX;
    CHECK(ilv_valid(&c) && !ilv_is_zero(&c), "a zero trim at its limit");
    c.r[4].zero[1] = -ILV_ZERO_MAX - 1;
    CHECK(!ilv_valid(&c), "a zero trim past it");
    c.r[4].zero[1] = 0;
    c.r[9].zero[0] = ILV_ZERO_MAX + 1;
    CHECK(!ilv_valid(&c), "CH1's too");
    c.r[9].zero[0] = 0;
    c.d0 = ILV_D0_MAX + 1;
    CHECK(!ilv_valid(&c), "d0 past the limit");
    c.d0 = -ILV_D0_MAX;
    c.unit[1] = 1;
    CHECK(ilv_valid(&c) && !ilv_is_zero(&c), "a unit tag is valid, and d0 is still a trim");
    c.d0 = 0;
    CHECK(ilv_is_zero(&c), "the tag alone is no trim");
    c.d0 = -ILV_D0_MAX;
    c.unit[1] = 0;
    CHECK(ilv_valid(&c), "valid again");
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
