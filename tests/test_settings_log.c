// settings_log.c on a fake NOR flash: programming only clears bits, half-word by half-word; an erase takes two
// steps (half a page each), and a power cut can land on any step, leaving a torn record or a half-erased page.
#include <stdio.h>
#include <string.h>

#include "crc32.h"
#include "settings_log.h"

static int fails;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                          \
        }                                                     \
    } while (0)

#define BASE 0x0807B800U
#define MAXPAGE 2048U
// The ring's units: 1536 bytes, so the largest record (SLOG_MAX: 1040 bytes with header and CRC) fits; 27 56-byte
// records to a unit, the next unit's erase started after the ninth (less room left than the largest record needs)
#define RING_PAGE 1536U
#define RING_PER_UNIT 27U
#define RING_AHEAD 9U
#define RING_LAP (16U * RING_PER_UNIT)
static uint8_t mem[16 * RING_PAGE > 2 * MAXPAGE ? 16 * RING_PAGE : 2 * MAXPAGE];  // two pages, or a ring of 16 units
static long budget = -1;  // steps left before the power cut; -1 unlimited
static bool cut;
static unsigned seed = 1;
static int erases, erase_fail;

static bool step(void) {
    if (cut) return false;
    if (budget == 0) {
        cut = true;
        return false;
    }
    if (budget > 0) budget--;
    return true;
}

static unsigned rnd(void) {
    seed = seed * 1103515245U + 12345U;
    return seed >> 16;
}

static struct slog_flash fl;

static bool fake_erase(uint32_t addr) {
    uint32_t off = addr - BASE, half = fl.page / 2;
    if (off % fl.page || off >= fl.page * (fl.units ? fl.units : 2U)) return false;
    erases++;
    if (erase_fail) return false;
    for (uint32_t h = 0; h < 2; h++) {
        uint8_t *p = mem + off + h * half;
        if (!step()) {  // cut mid-erase: these bits only partly set
            for (uint32_t i = 0; i < half; i++) p[i] |= (uint8_t)rnd();
            return false;
        }
        memset(p, 0xFF, half);
    }
    return true;
}

static bool fake_program(uint32_t addr, const void *data, size_t n) {
    uint32_t off = addr - BASE;
    const uint8_t *d = data;
    if (off % 2 || n % 2 || off + n > fl.page * (fl.units ? fl.units : 2U)) return false;
    for (size_t i = 0; i < n; i += 2) {
        if (!step()) return false;
        mem[off + i] &= d[i];
        mem[off + i + 1] &= d[i + 1];
    }
    return memcmp(mem + off, data, n) == 0;
}

// A ring's erase: done at once (torn if the power is cut), then the chip reports busy for a few polls
static int busy_polls;
static bool fake_erase_start(uint32_t addr) {
    busy_polls = 3;
    return fake_erase(addr);
}
static bool fake_busy(void) { return busy_polls > 0 && busy_polls--; }

static void reset_ring(void) {
    memset(mem, 0xFF, sizeof mem);
    fl = (struct slog_flash){.mem = mem, .addr = BASE, .page = RING_PAGE, .erase = fake_erase, .program = fake_program,
                             .units = 16, .erase_start = fake_erase_start, .busy = fake_busy};
    budget = -1;
    cut = false;
    erase_fail = 0;
    busy_polls = 0;
}

static void reset(uint32_t page) {
    memset(mem, 0xFF, sizeof mem);
    fl = (struct slog_flash){.mem = mem, .addr = BASE, .page = page, .erase = fake_erase, .program = fake_program};
    budget = -1;
    cut = false;
    erase_fail = 0;
}

struct payload {
    uint32_t n;
    uint8_t fill[36];
};

static struct payload make(uint32_t n) {
    struct payload p;
    p.n = n;
    for (unsigned i = 0; i < sizeof p.fill; i++) p.fill[i] = (uint8_t)(n * 7U + i);
    return p;
}

static bool write_n(uint32_t n) {
    struct payload p = make(n);
    return slog_write(&fl, 1, &p, sizeof p);
}

// 0: none; else the payload's n (and the rest checked)
static uint32_t read_n(void) {
    struct payload p;
    if (!slog_read(&fl, 1, &p, sizeof p)) return 0;
    struct payload want = make(p.n);
    CHECK(memcmp(&p, &want, sizeof p) == 0);
    return p.n;
}

static void basics(void) {
    reset(MAXPAGE);
    CHECK(read_n() == 0);
    CHECK(!slog_write_erases(&fl, sizeof(struct payload)));
    CHECK(write_n(1));
    CHECK(read_n() == 1);
    CHECK(write_n(2));
    CHECK(read_n() == 2);
    struct payload p;
    CHECK(!slog_read(&fl, 2, &p, sizeof p));      // another version: defaults
    CHECK(!slog_read(&fl, 1, &p, sizeof p - 4));  // another size: defaults
    uint8_t big[SLOG_MAX + 1] = {0};
    CHECK(!slog_write(&fl, 1, big, sizeof big));
    CHECK(read_n() == 2);
}

// Many writes: the pages alternate, the newest always reads back, erases only at a page change
static void rollover(uint32_t page) {
    reset(page);
    uint32_t per_page = page / 56U;  // 12 + 40 + 4 bytes a record
    erases = 0;
    for (uint32_t n = 1; n <= 10 * per_page + 3; n++) {
        bool will_erase = slog_write_erases(&fl, sizeof(struct payload));
        int before = erases;
        CHECK(write_n(n));
        CHECK(read_n() == n);
        CHECK(will_erase == (erases != before));
        if (n <= per_page) CHECK(erases == 0);
    }
    CHECK(erases >= 9 && erases <= 11);  // one per page change: the target page is already blank
}

// A version change: the newest record has the old version, so defaults apply until the next write
static void version_change(void) {
    reset(MAXPAGE);
    uint8_t v1[8] = {1, 2, 3, 4, 5, 6, 7, 8}, v2[12] = {9}, out[12];
    CHECK(slog_write(&fl, 1, v1, sizeof v1));
    CHECK(!slog_read(&fl, 2, out, sizeof v2));
    CHECK(slog_write(&fl, 2, v2, sizeof v2));
    CHECK(slog_read(&fl, 2, out, sizeof v2) && memcmp(out, v2, sizeof v2) == 0);
    CHECK(!slog_read(&fl, 1, out, sizeof v1));  // never an older record of the old version
}

static void corrupt(void) {
    reset(MAXPAGE);
    CHECK(write_n(1));
    CHECK(write_n(2));
    mem[56 + 20] ^= 0x10;  // a bit of record 2's payload
    CHECK(read_n() == 1);
    CHECK(write_n(3));
    CHECK(read_n() == 3);

    reset(MAXPAGE);
    CHECK(write_n(1));
    CHECK(write_n(2));
    mem[56] = 0x12;  // record 2's magic: the rest of the page can't be walked
    CHECK(read_n() == 1);
    erases = 0;
    CHECK(slog_write_erases(&fl, sizeof(struct payload)));
    CHECK(write_n(3));  // to the other page, then the damaged one erased
    CHECK(read_n() == 3);
    CHECK(erases == 1);
    CHECK(mem[0] == 0xFF);
    CHECK(write_n(4));
    CHECK(read_n() == 4);

    reset(MAXPAGE);  // both pages garbage: defaults, and the log starts over
    for (unsigned i = 0; i < sizeof mem; i++) mem[i] = (uint8_t)rnd();
    CHECK(read_n() == 0);
    CHECK(write_n(7));
    CHECK(read_n() == 7);
    CHECK(write_n(8));
    CHECK(read_n() == 8);

    reset(MAXPAGE);  // a length beyond the page in the header
    CHECK(write_n(1));
    mem[56 + 0] = 0x4F, mem[56 + 1] = 0x53, mem[56 + 2] = 0x53, mem[56 + 3] = 0x54;
    mem[56 + 10] = 0xFF, mem[56 + 11] = 0x7F;
    CHECK(read_n() == 1);
    CHECK(write_n(2));
    CHECK(read_n() == 2);

    reset(256);  // an erase that fails: nothing written, the old record stands
    for (uint32_t n = 1; n <= 4; n++) CHECK(write_n(n));
    mem[256] = 0;  // the other page not blank, so it needs an erase first
    erase_fail = 1;
    CHECK(!write_n(5));
    CHECK(read_n() == 4);
    erase_fail = 0;
    CHECK(write_n(6));
    CHECK(read_n() == 6);
}

// A power cut at every step of a write, from several starting states (empty, part full, one record short of
// full, after a page change): afterwards the old or the new record reads back, and the log keeps working.
static void power_cuts(uint32_t page) {
    uint32_t per_page = page / 56U;
    uint32_t starts[] = {0, 1, per_page - 1, per_page, per_page + 1, 2 * per_page, 3 * per_page - 1};
    int cases = 0;
    for (unsigned s = 0; s < sizeof starts / sizeof starts[0]; s++) {
        for (long k = 0;; k++) {
            reset(page);
            for (uint32_t n = 1; n <= starts[s]; n++) CHECK(write_n(n));
            uint32_t old = starts[s], now = old + 1;
            budget = k;
            bool ok = write_n(now);
            bool was_cut = cut;
            budget = -1;  // power back
            cut = false;
            uint32_t got = read_n();
            if (ok) CHECK(got == now);
            else CHECK(got == old || got == now);
            if (!(got == old || got == now)) printf("  start %u, cut after %ld steps: read %u\n", old, k, got);
            CHECK(write_n(now + 1));
            CHECK(read_n() == now + 1);
            CHECK(write_n(now + 2));
            CHECK(read_n() == now + 2);
            cases++;
            if (!was_cut) break;  // the write finished inside the budget: every step has been cut once
        }
    }
    CHECK(cases > 100);
}

// Every length up to SLOG_MAX, not only whole words: it reads back, in place, with its checksum; two units and a ring
static void lengths(void) {
    static uint8_t big[SLOG_MAX], back[SLOG_MAX];
    for (unsigned i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 31U + (i >> 8) + 1U);
    for (int ring = 0; ring < 2; ring++) {
        for (uint16_t len = 1; len <= SLOG_MAX; len++) {
            if (ring) reset_ring();
            else reset(MAXPAGE);
            uint16_t ver = 0, got = 0;
            uint32_t crc = 0;
            CHECK(write_n(1) && slog_write(&fl, 7, big, len));
            CHECK(slog_read(&fl, 7, back, len) && memcmp(back, big, len) == 0);
            CHECK(slog_newest_sum(&fl, &ver, &got, &crc) && ver == 7 && got == len && crc == crc32(0, big, len));
            uint32_t pad = (len + 3U) & ~3U;  // zeros up to the word, the CRC over them too, blank flash after
            for (uint32_t i = len; i < pad; i++) CHECK(mem[56 + SLOG_HEADER + i] == 0);
            uint32_t want = crc32(0, mem + 56, SLOG_HEADER + pad);
            CHECK(memcmp(mem + 56 + SLOG_HEADER + pad, &want, 4) == 0 && mem[56 + SLOG_HEADER + pad + 4] == 0xFF);
            CHECK(write_n(2) && read_n() == 2);  // the next record starts at the right place
        }
    }
}

// The largest record cut at every step: the one before it or it reads back, and the log goes on
static void big_cuts(void) {
    static uint8_t big[SLOG_MAX], back[SLOG_MAX];
    memset(big, 0x5A, sizeof big);
    for (int ring = 0; ring < 2; ring++) {
        for (long k = 0;; k++) {
            if (ring) reset_ring();
            else reset(MAXPAGE);
            CHECK(write_n(1));
            budget = k;
            bool ok = slog_write(&fl, 1, big, sizeof big), was_cut = cut;
            budget = -1;
            cut = false;
            bool is_new = slog_read(&fl, 1, back, sizeof back);
            CHECK(is_new ? memcmp(back, big, sizeof big) == 0 : !ok && read_n() == 1);
            CHECK(write_n(2) && read_n() == 2 && write_n(3) && read_n() == 3);
            if (!was_cut) break;
        }
    }
}

// --- records of any length: blocks appended by later builds (settings.c's scheme, on a three-block struct) ---

struct rec3 {
    uint8_t core[12];  // block 0: must be 1..9 each; a bad one refuses the record
    uint8_t mid[8];    // block 1: bytes below 100
    uint8_t tail[4];   // block 2: bytes below 100
};

static bool core_ok(const void *b) {
    const uint8_t *p = b;
    for (int i = 0; i < 12; i++) {
        if (p[i] < 1 || p[i] > 9) return false;
    }
    return true;
}

static bool low_ok(const void *b) {
    const uint8_t *p = b;
    return p[0] < 100 && p[1] < 100 && p[2] < 100 && p[3] < 100;  // the first four bytes of the block
}

static const struct slog_block blk[] = {{12, core_ok}, {20, low_ok}, {24, low_ok}};
static const struct rec3 defs = {{9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9}, {50, 50, 50, 50, 50, 50, 50, 50}, {60, 60, 60, 60}};

// A stored record of LEN bytes (a prefix of a 40-byte pattern, 3 for the core, 4 for the rest), loaded
static int load_len(uint16_t len, struct rec3 *out, bool (*patch)(uint8_t *)) {
    uint8_t pat[40];
    for (int i = 0; i < 40; i++) pat[i] = (uint8_t)(i < 12 ? 3 : 4 + i % 4);
    if (patch) patch(pat);
    reset(MAXPAGE);
    CHECK(slog_write(&fl, 1, pat, len));
    uint8_t raw[SLOG_MAX];
    uint16_t got = 0;
    CHECK(slog_read_any(&fl, 1, raw, sizeof raw, &got) && got == len);
    return slog_merge(out, &defs, sizeof *out, blk, 3, raw, got);
}

static void any_length(void) {
    struct rec3 r;
    // 12 bytes: the core only; the mid and tail blocks keep their defaults
    CHECK(load_len(12, &r, NULL) == 1);
    CHECK(r.core[0] == 3 && r.core[11] == 3 && memcmp(r.mid, defs.mid, 8) == 0 && memcmp(r.tail, defs.tail, 4) == 0);
    // 20 bytes: core and mid
    CHECK(load_len(20, &r, NULL) == 2);
    CHECK(r.core[5] == 3 && r.mid[0] == 4 + 12 % 4 && memcmp(r.tail, defs.tail, 4) == 0);
    // 24 bytes: all of it
    CHECK(load_len(24, &r, NULL) == 3);
    CHECK(r.mid[7] == 4 + 19 % 4 && r.tail[0] == 4 + 20 % 4 && r.tail[3] == 4 + 23 % 4);
    // longer than this build knows (a newer one's 40 bytes): the known prefix, the rest ignored
    CHECK(load_len(40, &r, NULL) == 3);
    CHECK(r.core[0] == 3 && r.tail[3] == 4 + 23 % 4);
    // cut inside a block (16 bytes: the mid block is half there): the half block is not used
    CHECK(load_len(16, &r, NULL) == 1);
    CHECK(memcmp(r.mid, defs.mid, 8) == 0 && memcmp(r.tail, defs.tail, 4) == 0);
    // fewer bytes than the core: refused
    CHECK(load_len(8, &r, NULL) == -1);
}

static bool break_mid(uint8_t *p) { p[13] = 200; return true; }  // inside block 1's checked bytes
static bool break_tail(uint8_t *p) { p[21] = 255; return true; }
static bool break_core(uint8_t *p) { p[3] = 0; return true; }

static void bad_block(void) {
    struct rec3 r;
    // a bad mid block takes its defaults alone; the core and the tail load
    CHECK(load_len(24, &r, break_mid) == 2);
    CHECK(r.core[0] == 3 && memcmp(r.mid, defs.mid, 8) == 0 && r.tail[0] == 4 + 20 % 4);
    // a bad tail takes its defaults alone
    CHECK(load_len(24, &r, break_tail) == 2);
    CHECK(r.core[0] == 3 && r.mid[0] == 4 + 12 % 4 && memcmp(r.tail, defs.tail, 4) == 0);
    // a bad core refuses everything
    CHECK(load_len(24, &r, break_core) == -1);
    // slog_read_any follows the version and the record's checksum like slog_read
    uint8_t raw[SLOG_MAX];
    uint16_t got = 0;
    reset(MAXPAGE);
    CHECK(!slog_read_any(&fl, 1, raw, sizeof raw, &got));
    uint8_t pat[24] = {1};
    CHECK(slog_write(&fl, 2, pat, sizeof pat));
    CHECK(!slog_read_any(&fl, 1, raw, sizeof raw, &got) && slog_read_any(&fl, 2, raw, 10, &got) && got == 24);
    mem[SLOG_HEADER + 3] ^= 0x01;  // a flipped payload bit: the record is invalid, none is read
    CHECK(!slog_read_any(&fl, 2, raw, sizeof raw, &got));
}


// --- a ring of 16 units (the data flash's, at RING_PAGE bytes a unit so that it wraps often) ---

static enum slog_result try_n(uint32_t n, unsigned *busy) {
    struct payload p = make(n);
    enum slog_result r;
    while ((r = slog_try_write(&fl, 1, &p, sizeof p)) == SLOG_BUSY) {
        if (busy) (*busy)++;
    }
    return r;
}

static void ring_basics(void) {
    reset_ring();
    CHECK(read_n() == 0 && !slog_write_erases(&fl, sizeof(struct payload)));
    unsigned busy = 0;
    int e0 = erases;
    for (uint32_t n = 1; n <= 1200; n++) {
        CHECK(try_n(n, &busy) == SLOG_OK);
        CHECK(read_n() == n);
        busy_polls = 0;  // the erase of the next unit is long over before the next save, 3 s later
    }
    CHECK(busy == 0);  // every erase was done ahead of need
    CHECK(erases - e0 >= (int)(1200 / RING_PER_UNIT) - 16 && erases - e0 <= (int)(1200 / RING_PER_UNIT) + 1);
    // the same through the blocking call; and a write that finds its unit still erasing is told to wait
    reset_ring();
    for (uint32_t n = 1; n <= 70; n++) CHECK(write_n(n) && read_n() == n);
    CHECK(slog_write_erases(&fl, sizeof(struct payload)) || read_n() == 70);
    reset_ring();
    const uint32_t trig = RING_LAP - RING_PER_UNIT + RING_AHEAD;  // unit 15's ninth record
    for (uint32_t n = 1; n < trig; n++) CHECK(try_n(n, NULL) == SLOG_OK);
    busy_polls = 0;
    // this record leaves unit 15 less room than a record can need: the erase of unit 0 starts, the chip is busy
    CHECK(try_n(trig, NULL) == SLOG_OK);
    CHECK(busy_polls == 3);
    struct payload p = make(trig + 1);
    CHECK(slog_try_write(&fl, 1, &p, sizeof p) == SLOG_BUSY);  // not yet: the chip is still erasing
    CHECK(read_n() == trig);
    busy_polls = 0;
    for (uint32_t n = trig + 1; n <= RING_LAP; n++) CHECK(try_n(n, NULL) == SLOG_OK && read_n() == n);
    CHECK(try_n(RING_LAP + 1, NULL) == SLOG_OK && read_n() == RING_LAP + 1);  // to the erased unit 0
    // records of other lengths: a 12-byte payload (24 bytes a record) fits 64 to a unit
    reset_ring();
    uint8_t small[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}, back[12];
    for (int i = 0; i < 1200; i++) {
        small[0] = (uint8_t)i;
        CHECK(slog_write(&fl, 1, small, sizeof small));
        CHECK(slog_read(&fl, 1, back, sizeof back) && memcmp(back, small, sizeof back) == 0);
    }
}

// A torn record leaves its header's sequence number behind; the next record must number past it, or it ties with the
// first record of an older unit and falls out of the two units the scan reads (found by a second cut in the reboot)
static void ring_torn_numbers(void) {
    reset_ring();
    for (uint32_t n = 1; n <= 15; n++) {
        CHECK(write_n(n));  // with no valid record the ring starts in its first blank unit: this one
        mem[(n - 1) * RING_PAGE + 40] ^= 0x01;  // and the record just written is torn
        CHECK(read_n() == 0);
    }
    CHECK(write_n(77) && read_n() == 77);
    for (uint32_t n = 1; n <= 9; n++) CHECK(write_n(80 + n) && read_n() == 80 + n);
    // the newest unit's first record torn while an older unit holds the newest valid one
    reset_ring();
    for (uint32_t n = 1; n <= RING_PER_UNIT + 1; n++) CHECK(write_n(n));  // unit 0 full, unit 1 has the next record
    mem[RING_PAGE + 40] ^= 0x01;
    CHECK(read_n() == RING_PER_UNIT);
    for (uint32_t n = 6; n <= 30; n++) CHECK(write_n(n) && read_n() == n);
}

// A record as a build with SLOG_MAX 128 writes it: numbered past the short records it saw, at the unit's next place
static uint32_t old_build_record(uint32_t at, uint32_t seq, uint32_t n) {
    struct payload p = make(n);
    uint8_t rec[SLOG_HEADER + sizeof p + 4];
    uint32_t words[3] = {SLOG_MAGIC, seq, 1U | (uint32_t)sizeof p << 16};
    memcpy(rec, words, sizeof words);  // little-endian, as the ring's own
    memcpy(rec + SLOG_HEADER, &p, sizeof p);
    uint32_t crc = crc32(0, rec, sizeof rec - 4);
    memcpy(rec + sizeof rec - 4, &crc, 4);
    memcpy(mem + at, rec, sizeof rec);
    return at + (uint32_t)sizeof rec;
}

// Downgrade and back (review 2026-12-04): unit 0 holds short record 1 and long ones 2-6 (filling it); the older build
// skips the long ones, loads 1 and writes 2-3 into unit 1. Back on this build, its 3 is the newest, not the long 6.
static void ring_downgrade(void) {
    reset_ring();
    CHECK(write_n(1));
    uint8_t big[280] = {0};
    for (int i = 0; i < 5; i++) CHECK(slog_write(&fl, 1, big, sizeof big));
    CHECK(slog_newest_len(&fl, 1) == sizeof big && mem[RING_PAGE] == 0xFF);
    old_build_record(old_build_record(RING_PAGE, 2, 40), 3, 41);
    CHECK(read_n() == 41);
    CHECK(write_n(42) && read_n() == 42);  // numbered past the long ones (7), after 41 in unit 1
    CHECK(mem[RING_PAGE + 2 * 56 + 4] == 7);
}

static void ring_power_cuts(void) {
    // unit edges, the erase ahead (after a unit's ninth), the lap's wrap and the second lap
    uint32_t starts[] = {0, 1, RING_AHEAD - 1, RING_AHEAD, RING_PER_UNIT - 1, RING_PER_UNIT, RING_PER_UNIT + 1,
                         RING_LAP - RING_PER_UNIT + RING_AHEAD - 1, RING_LAP - RING_PER_UNIT + RING_AHEAD,
                         RING_LAP - RING_PER_UNIT + RING_AHEAD + 1, RING_LAP - 1, RING_LAP, RING_LAP + 1,
                         2 * RING_LAP - 1, 2 * RING_LAP, 2 * RING_LAP + 1};
    int cases = 0;
    for (unsigned s = 0; s < sizeof starts / sizeof starts[0]; s++) {
        for (int tear = 0; tear < 2; tear++) {
            for (long k = 0;; k++) {
                reset_ring();
                for (uint32_t n = 1; n <= starts[s]; n++) CHECK(write_n(n));
                uint32_t old = starts[s], now = old + 1;
                budget = k;
                seed = 1U + (uint32_t)k + (uint32_t)tear * 977U;
                bool ok = write_n(now);
                bool was_cut = cut;
                budget = -1;
                cut = false;
                busy_polls = 0;
                uint32_t got = read_n();
                if (ok) CHECK(got == now);
                else CHECK(got == old || got == now);
                if (!(got == old || got == now)) printf("  ring start %u, cut after %ld steps: read %u\n", old, k, got);
                for (uint32_t j = 1; j <= 6; j++) CHECK(write_n(now + j) && read_n() == now + j);
                cases++;
                if (!was_cut) break;
            }
            (void)tear;
        }
    }
    CHECK(cases > 800);
}

int main(void) {
    basics();
    rollover(256);
    rollover(MAXPAGE);
    version_change();
    corrupt();
    any_length();
    bad_block();
    lengths();
    big_cuts();
    power_cuts(256);
    power_cuts(MAXPAGE);
    ring_basics();
    ring_torn_numbers();
    ring_downgrade();
    ring_power_cuts();
    printf("%s\n", fails ? "settings_log: FAILED" : "settings_log: OK");
    return fails != 0;
}
