// refs.c (reference waveforms in the data flash) on the fake chip: save, read back, clear, the spare sector erased ahead
// and never waited for, the newest of two sectors after a reboot, a power cut at every step of a save (the old reference
// or the new one, whole), damaged sectors, a chip that won't erase, and no write outside the references' 8 sectors.
#include <stdio.h>
#include <string.h>

#include "dataflash.h"
#include "fake_dataflash.h"
#include "refs.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static int8_t pts[REF_POINTS], got[REF_POINTS];

static void make(unsigned seed) {
    for (unsigned i = 0; i < REF_POINTS; i++) pts[i] = (int8_t)((i * 7U + seed * 31U) % 201U) - 100;
}

static void pass(void) {
    fd.now_ns += 1000000U;
    refs_poll(true);
}

static unsigned idle(void) {
    unsigned n = 0;
    while (refs_active() && n < 10000 && !fd.cut) {
        pass();
        n++;
    }
    return n;
}

static void boot(void) {
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
    refs_init();
}

static void fresh(void) {
    fd_reset();
    fd.erase_us = 30000;
    boot();
    idle();
}

static struct ref_info info(uint8_t ch, uint8_t range) { return (struct ref_info){0, ch, range, 1, 13, -50, 7, 0, 0}; }

// Reference N holds the points of SEED and INFO's fields
static bool holds(unsigned n, unsigned seed, uint8_t ch, uint8_t range) {
    make(seed);
    struct ref_info i;
    if (!refs_info(n, &i) || i.ch != ch || i.range != range || i.probe != 1 || i.timebase != 13 || i.pos != -50 || i.hoff != 7) {
        return false;
    }
    memset(got, 0, sizeof got);
    if (!refs_read(n, 0, got, REF_POINTS) || memcmp(got, pts, sizeof got) != 0) return false;
    int8_t part[10];
    return refs_read(n, 590, part, 10) && memcmp(part, pts + 590, 10) == 0 && !refs_read(n, 591, part, 10);
}

static enum ref_result save(unsigned n, unsigned seed, uint8_t ch, uint8_t range) {
    make(seed);
    struct ref_info i = info(ch, range);
    return refs_save(n, &i, pts);
}

static void basics(void) {
    fresh();
    CHECK(!refs_active() && fd.erases == 0);  // a blank chip: nothing to erase
    for (unsigned n = 0; n < REF_SLOTS; n++) CHECK(!refs_valid(n) && !refs_read(n, 0, got, 1));
    uint32_t sig = refs_signature();
    CHECK(save(0, 1, 1, 6) == REF_OK && holds(0, 1, 1, 6) && refs_signature() != sig);
    CHECK(save(2, 2, 2, 3) == REF_OK && holds(2, 2, 2, 3) && !refs_valid(1) && !refs_valid(3));
    CHECK(refs_active() && save(0, 3, 1, 7) == REF_BUSY);  // R1's old sector is now the spare, not yet checked
    CHECK(idle() <= 4 && fd.erases == 0);  // blank (never written): one pass each
    CHECK(save(0, 3, 1, 7) == REF_OK && holds(0, 3, 1, 7));
    CHECK(save(0, 4, 1, 8) == REF_BUSY && holds(0, 3, 1, 7));  // the spare holds the first save: not erased yet
    unsigned passes = idle();
    CHECK(passes >= 30 && passes < 200 && fd.erases == 1);  // polled over ~30 passes, not waited for
    CHECK(save(0, 4, 1, 8) == REF_OK && holds(0, 4, 1, 8));
    idle();
    // after a reboot: the newest sector of each, the same data
    boot();
    CHECK(holds(0, 4, 1, 8) && holds(2, 2, 2, 3) && !refs_valid(1));
    idle();
    CHECK(save(1, 5, 2, 9) == REF_OK && holds(1, 5, 2, 9));
    struct ref_info a, b;
    CHECK(refs_info(1, &b) && refs_info(0, &a) && b.seq > a.seq);
    // The fine timebase and V/div it was taken at, over a reboot
    idle();
    make(6);
    a = info(1, 8), a.tb_fine = 0x8D5B, a.v_fine = 0x7E5;
    CHECK(refs_save(2, &a, pts) == REF_OK);
    boot();
    CHECK(refs_info(2, &b) && b.tb_fine == 0x8D5B && b.v_fine == 0x7E5 && b.range == 8);
    idle();
    CHECK(save(2, 2, 2, 3) == REF_OK && refs_info(2, &b) && b.tb_fine == 0 && b.v_fine == 0 && refs_info(0, &a));
    // clear: an empty one at once, a full one through its spare, and it stays cleared after a reboot
    idle();
    CHECK(refs_clear(3) == REF_OK && refs_clear(1) == REF_OK && !refs_valid(1) && !refs_read(1, 0, got, 1));
    idle();
    boot();
    CHECK(!refs_valid(1) && holds(0, 4, 1, 8) && holds(2, 2, 2, 3));
    CHECK(refs_save(4, &a, pts) == REF_NO_CHIP && !refs_valid(4) && !refs_read(4, 0, got, 1));
    CHECK(fd_clean_refs() && fd.ref_touched > 0);
}

// While an erase runs on the chip nothing is read or written (a read would wait for it), and no erase starts unasked
static void no_wait(void) {
    fresh();
    CHECK(save(0, 1, 1, 6) == REF_OK);
    pass();
    CHECK(save(0, 2, 1, 6) == REF_OK);  // the spare now holds save 1's sector
    refs_poll(false);
    CHECK(refs_active() && fd.erases == 0 && save(0, 3, 1, 6) == REF_BUSY);  // not allowed to erase: still pending
    pass();  // started
    CHECK(df_busy() && !refs_read(0, 0, got, 1) && save(1, 4, 1, 6) == REF_BUSY);
    idle();
    CHECK(holds(0, 2, 1, 6) && save(1, 4, 1, 6) == REF_OK && save(0, 3, 1, 6) == REF_OK && fd_clean_refs());
}

// A chip that won't erase there: the reference keeps its trace and takes no more saves; the others go on
static void erase_fails(void) {
    fresh();
    CHECK(save(0, 1, 1, 6) == REF_OK);
    pass();
    CHECK(save(0, 2, 1, 6) == REF_OK);
    fd.protect = true;
    idle();
    CHECK(!refs_active() && save(0, 3, 1, 6) == REF_BUSY && holds(0, 2, 1, 6));
    fd.protect = false;
    CHECK(save(1, 4, 2, 6) == REF_OK && holds(1, 4, 2, 6));
}

// A bit flipped in the points or the header: that sector is not taken, the other one is
static void damage(void) {
    fresh();
    CHECK(save(0, 1, 1, 6) == REF_OK);
    idle();
    CHECK(save(0, 2, 1, 6) == REF_OK);  // sector 0 holds save 1 (spare, not erased yet), sector 1 save 2
    uint32_t s1 = DF_REF_BASE + DF_SECTOR;
    fd_poke(s1 + 0x100U + 300U, fd_mem[s1 + 0x100U + 300U] ^ 0x04U);
    boot();
    CHECK(holds(0, 1, 1, 6));  // the older one, whole
    fd_poke(DF_REF_BASE + 4U, fd_mem[DF_REF_BASE + 4U] ^ 0x01U);  // its header too
    boot();
    CHECK(!refs_valid(0));
    idle();
    CHECK(save(0, 3, 1, 6) == REF_OK && holds(0, 3, 1, 6));
    idle();
    boot();
    CHECK(holds(0, 3, 1, 6) && fd_clean_refs());
}

// A power cut at step K of a save over an older one: after the reboot R1 is the old or the new trace, whole
static void cuts(void) {
    unsigned old_seen = 0, new_seen = 0;
    for (long k = 0; k < 900; k += 7) {
        for (int tear = 0; tear < 2; tear++) {
            fresh();
            CHECK(save(0, 1, 1, 6) == REF_OK);
            idle();
            fd.tear = tear;
            fd.steps = 0;
            fd.budget = k;
            save(0, 2, 1, 6);
            fd_power_cycle();
            fd.tear = 0;
            boot();
            if (holds(0, 2, 1, 6)) {
                new_seen++;
            } else {
                CHECK(holds(0, 1, 1, 6));
                old_seen++;
            }
            idle();  // the next save works
            CHECK(save(0, 3, 1, 6) == REF_OK && holds(0, 3, 1, 6) && fd_clean_refs());
        }
    }
    CHECK(old_seen > 0 && new_seen > 0);
}

// Without a ready chip nothing is touched
static void no_chip(void) {
    fd_reset();
    fd.id[0] = 0xEF;
    df_init(&fd_bus);
    CHECK(df_open() == DF_WRONG_ID);
    refs_init();
    refs_poll(true);
    CHECK(!refs_active() && save(0, 1, 1, 6) == REF_NO_CHIP && refs_clear(0) == REF_NO_CHIP && !refs_valid(0));
    CHECK(fd.progs == 0 && fd.erases == 0);
}

int main(void) {
    basics();
    no_wait();
    erase_fails();
    damage();
    cuts();
    no_chip();
    if (fails) {
        printf("%d failure(s)\n", fails);
        return 1;
    }
    printf("refs: all passed\n");
    return 0;
}
