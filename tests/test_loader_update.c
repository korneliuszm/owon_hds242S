// loader_update.c on a fake NOR flash: programming only clears bits, half-word by half-word; an erase takes two
// steps (half a page each); a power cut can land on any step and leaves a torn half-word or half-erased page.
// Every write goes through the main image's flash policy with the slot armed, so a stray write is counted.
#include <stdlib.h>

#include "flash_policy.h"
#include "loader_update.h"
#include "slot_fixtures.h"

static uint8_t mem[FLASH_BYTES], before[FLASH_BYTES];
static uint8_t img[2][SLOT_IMAGE_MAX];
static long budget = -1;  // steps left before the power cut; -1 unlimited
static bool cut;
static int armed = -1, violations, feeds;

static bool step(void) {
    if (cut) return false;
    if (budget == 0) {
        cut = true;
        return false;
    }
    if (budget > 0) budget--;
    return true;
}

static bool in_policy(uint32_t addr, size_t n) { return flash_policy_app(addr, n, armed); }

static bool fake_erase(uint32_t addr) {
    if (addr % FLASH_PAGE || !in_policy(addr, FLASH_PAGE)) {
        violations++;
        return false;
    }
    uint8_t *p = mem + (addr - STAGE0_BASE);
    for (int h = 0; h < 2; h++) {
        if (!step()) {
            for (uint32_t i = 0; i < FLASH_PAGE / 2; i++) p[h * FLASH_PAGE / 2 + i] |= (uint8_t)rnd();
            return false;
        }
        memset(p + h * FLASH_PAGE / 2, 0xFF, FLASH_PAGE / 2);
    }
    return true;
}

static bool fake_program(uint32_t addr, const void *data, size_t n) {
    if (addr % 2 || n % 2 || !in_policy(addr, n)) {
        violations++;
        return false;
    }
    uint8_t *p = mem + (addr - STAGE0_BASE);
    const uint8_t *d = data;
    for (size_t i = 0; i < n; i += 2) {
        if (!step()) {
            p[i] &= d[i] | (uint8_t)rnd();  // a half-word caught half way
            p[i + 1] &= d[i + 1] | (uint8_t)rnd();
            return false;
        }
        p[i] &= d[i];
        p[i + 1] &= d[i + 1];
    }
    return memcmp(p, d, n) == 0;
}

static void fake_arm(int slot) { armed = slot; }
static void fake_feed(void) { feeds++; }

static const struct lu_flash fl = {mem, fake_erase, fake_program, fake_arm, fake_feed, LU_BOOTED_UNKNOWN};
static struct lu_blob blob;

// Slot B's link as a patch on slot A's (the format of loader_update.h), a run at most 255 bytes
static uint32_t make_patch(uint8_t *out, const uint8_t *a, const uint8_t *b, uint32_t len) {
    uint32_t n = 0, pos = 0, i = 0;
    while (i < len) {
        if (a[i] == b[i]) {
            i++;
            continue;
        }
        uint32_t s = i;
        while (i < len && i - s < 255 && a[i] != b[i]) i++;
        out[n++] = (uint8_t)(s - pos);
        out[n++] = (uint8_t)((s - pos) >> 8);
        out[n++] = (uint8_t)(i - s);
        memcpy(out + n, b + s, i - s);
        n += i - s;
        pos = i;
    }
    return n;
}

static bool patched_mode;  // the blob carries B as a patch on A, as the main image does
static uint8_t patch_buf[3 * SLOT_IMAGE_MAX];
static void make_blob(uint32_t len, uint32_t version) {
    make_loader(img[0], len, 0, version);
    if (!patched_mode) {
        make_loader(img[1], len, 1, version);
        blob = (struct lu_blob){{img[0], img[1]}, {len, len}, NULL, 0};
        return;
    }
    memcpy(img[1], img[0], len);
    put32(img[1] + 4, SLOT_BASE(1) + 0x41U);  // the links differ in a few addresses
    for (uint32_t i = 300; i < len; i += 61 + i % 7) img[1][i] ^= 0xA5;
    for (uint32_t i = 1000; i < 1400 && i < len; i++) img[1][i] ^= 0x3C;  // a run over 255 bytes, over a chunk edge
    img[1][len - 1] ^= 1;
    uint32_t n = make_patch(patch_buf, img[0], img[1], len);
    blob = (struct lu_blob){{img[0], NULL}, {len, len}, patch_buf, n};
}

// Flash with slot A at version VA and slot B at VB (0: erased), each image LEN bytes, no main image
static void setup(uint32_t va, uint32_t vb, uint32_t len) {
    memset(mem, 0xFF, sizeof mem);
    uint8_t old[SLOT_IMAGE_MAX];
    if (va) {
        make_loader(old, len, 0, va);
        put_slot(mem, 0, old, len, va);
    }
    if (vb) {
        make_loader(old, len, 1, vb);
        put_slot(mem, 1, old, len, vb);
    }
    budget = -1;
    cut = false;
    armed = -1;
}

// Everything but slot S, as it was in BEFORE
static bool others_untouched(int s) {
    uint32_t lo = SLOT_BASE(s) - STAGE0_BASE;
    return memcmp(mem, before, lo) == 0 &&
           memcmp(mem + lo + SLOT_SIZE, before + lo + SLOT_SIZE, FLASH_BYTES - lo - SLOT_SIZE) == 0;
}

// Only slot B and A were written, nothing else
static bool others_untouched_2(void) {
    uint32_t lo = SLOT_A_BASE - STAGE0_BASE, hi = SLOT_B_BASE + SLOT_SIZE - STAGE0_BASE;
    return memcmp(mem, before, lo) == 0 && memcmp(mem + hi, before + hi, FLASH_BYTES - hi) == 0;
}

struct scenario {
    uint32_t va, vb, blob_v;
    int target;  // expected, -1: nothing to do
    const char *name;
};

static const struct scenario scenarios[] = {
    {3, 0, 4, 1, "A boots, B empty, newer loader"}, {0, 3, 4, 0, "B boots, A empty, newer loader"},
    {3, 3, 4, 1, "tie, A boots"}, {3, 5, 6, 0, "both valid, B newer"}, {5, 3, 6, 1, "both valid, A newer"},
    {0, 0, 4, 0, "neither boots"}, {3, 0, 3, 1, "same version, B restored"}, {0, 3, 3, 0, "same version, A restored"},
    {3, 3, 3, -1, "up to date"}, {5, 3, 4, -1, "older than A"}, {3, 5, 4, -1, "older than B"},
    {5, 0, 4, -1, "older, B empty: no downgrade"},
};

static void plain(void) {
    for (unsigned i = 0; i < sizeof scenarios / sizeof scenarios[0]; i++) {
        const struct scenario *c = &scenarios[i];
        uint32_t len = 5000;
        setup(c->va, c->vb, len);
        make_blob(len, c->blob_v);
        memcpy(before, mem, sizeof mem);
        struct lu_plan p;
        lu_plan(&fl, &blob, &p);
        if (c->target < 0) {
            if (p.status != LU_CURRENT) printf("  %s: plan %d\n", c->name, p.status), fails++;
            CHECK(!lu_write(&fl, &blob, &p));
            CHECK(memcmp(mem, before, sizeof mem) == 0);
            continue;
        }
        if (p.status != LU_NEEDED || p.target != c->target) printf("  %s: plan %d target %d\n", c->name, p.status, p.target), fails++;
        feeds = 0;
        CHECK(lu_write(&fl, &blob, &p));
        CHECK(feeds > 0);
        CHECK(armed == -1);
        CHECK(violations == 0);
        CHECK(others_untouched(c->target));
        struct slots s;
        slots_scan(mem, &s);
        CHECK(s.slot[c->target].valid && s.slot[c->target].version == c->blob_v);
        CHECK(s.slot[c->target].length == len);
        CHECK(memcmp(mem + (SLOT_BASE(c->target) - STAGE0_BASE), img[c->target], len) == 0);  // the link, byte for byte
        uint32_t was = c->va > c->vb ? c->va : c->vb;
        CHECK(s.active >= 0);
        if (c->blob_v > was) CHECK(s.active == c->target);  // newer than everything: it boots
        lu_plan(&fl, &blob, &p);
        if (!c->va && !c->vb) {  // neither booted: A written, and the spare B is next
            CHECK(p.status == LU_NEEDED && p.target == 1);
            CHECK(lu_write(&fl, &blob, &p));
            CHECK(others_untouched_2());
            lu_plan(&fl, &blob, &p);
        }
        if (p.status != LU_CURRENT) printf("  %s: plan %d after\n", c->name, p.status), fails++;  // nothing more to do
    }
}

static void refusals(void) {
    setup(3, 0, 4000);
    make_blob(4000, 4);
    struct lu_plan p;
    lu_plan(&fl, &blob, &p);
    p.target = 0;  // a plan naming the slot that boots
    memcpy(before, mem, sizeof mem);
    CHECK(!lu_write(&fl, &blob, &p));
    CHECK(memcmp(mem, before, sizeof mem) == 0);

    struct lu_blob bad;
    uint8_t tmp[2][5000];
    make_blob(4000, 4);
    memcpy(tmp[0], img[0], 4000);
    memcpy(tmp[1], img[1], 4000);
    bad = (struct lu_blob){{tmp[0], tmp[1]}, {4000, 4000}, NULL, 0};
    lu_plan(&fl, &bad, &p);
    CHECK(p.status == LU_NEEDED);
    bad = (struct lu_blob){{tmp[1], tmp[0]}, {4000, 4000}, NULL, 0};  // swapped links
    lu_plan(&fl, &bad, &p);
    CHECK(p.status == LU_BAD_BLOB);
    CHECK(!lu_write(&fl, &bad, &p));
    bad = (struct lu_blob){{tmp[0], tmp[1]}, {4000, SLOT_IMAGE_MAX + 2U}, NULL, 0};
    lu_plan(&fl, &bad, &p);
    CHECK(p.status == LU_BAD_BLOB);
    tmp[1][LOADER_TAG_OFF + 4] = 9;  // versions differ between the links
    bad = (struct lu_blob){{tmp[0], tmp[1]}, {4000, 4000}, NULL, 0};
    lu_plan(&fl, &bad, &p);
    CHECK(p.status == LU_BAD_BLOB);
    tmp[1][LOADER_TAG_OFF] ^= 1;  // no tag
    lu_plan(&fl, &bad, &p);
    CHECK(p.status == LU_BAD_BLOB);
    make_blob(4000, 4);
    memcpy(tmp[0], img[0], 4000);
    // B's entry point, as linked for B (A's has A's address), then optionally a version in the tag
    uint8_t pp[12] = {4, 0, 4};
    put32(pp + 3, SLOT_BASE(1) + 0x41U);
    bad = (struct lu_blob){{tmp[0], NULL}, {4000, 4000}, pp, 7};
    lu_plan(&fl, &bad, &p);
    CHECK(p.status == LU_NEEDED);  // the patch is all that makes B's vectors right
    bad = (struct lu_blob){{tmp[0], NULL}, {4000, 4000}, pp, 0};
    lu_plan(&fl, &bad, &p);
    CHECK(p.status == LU_BAD_BLOB);  // without it B's entry is A's
    pp[7] = LOADER_TAG_OFF + 4 - 8, pp[8] = 0, pp[9] = 1, pp[10] = 9;  // from the entry to the tag: B says 9, A 4
    bad = (struct lu_blob){{tmp[0], NULL}, {4000, 4000}, pp, 11};
    lu_plan(&fl, &bad, &p);
    CHECK(p.status == LU_BAD_BLOB);  // the links disagree on the version
    pp[10] = 4;
    lu_plan(&fl, &bad, &p);
    CHECK(p.status == LU_NEEDED);
    bad = (struct lu_blob){{NULL, tmp[1]}, {0, 4000}, NULL, 0};
    lu_plan(&fl, &bad, &p);
    CHECK(p.status == LU_BAD_BLOB);
    CHECK(memcmp(mem, before, sizeof mem) == 0);
    CHECK(violations == 0);
}

// A power cut at every step (STRIDE 1) or every STRIDE-th: the old loader still boots, or the new one does; stage 0,
// the other slot and everything else is untouched; and the next boot's update completes.
static int cut_cases;
static void power_cuts(const struct scenario *c, uint32_t len, long stride) {
    for (long k = 0;; k += stride) {
        setup(c->va, c->vb, len);
        make_blob(len, c->blob_v);
        memcpy(before, mem, sizeof mem);
        struct slots old;
        slots_scan(mem, &old);
        struct lu_plan p;
        lu_plan(&fl, &blob, &p);
        budget = k;
        bool ok = lu_write(&fl, &blob, &p);
        bool was_cut = cut;
        budget = -1;
        cut = false;  // power back
        CHECK(armed == -1);
        CHECK(violations == 0);
        CHECK(others_untouched(p.target));
        struct slots now;
        slots_scan(mem, &now);
        if (old.active >= 0) {  // a loader boots throughout
            CHECK(now.active >= 0);
            bool old_still = now.active == old.active && now.slot[old.active].version == old.slot[old.active].version &&
                             memcmp(mem + (SLOT_BASE(old.active) - STAGE0_BASE), before + (SLOT_BASE(old.active) - STAGE0_BASE), SLOT_SIZE) == 0;
            bool new_boots = now.active == p.target && now.slot[p.target].version == c->blob_v;
            if (!old_still && !new_boots) printf("  %s, len %u, cut after %ld: active %d v%u\n", c->name, len, k, now.active, now.active >= 0 ? now.slot[now.active].version : 0), fails++;
        }
        if (ok) CHECK(now.slot[p.target].valid);
        if (!ok && !now.slot[p.target].valid) {  // the next boot's update completes it
            struct lu_plan again;
            lu_plan(&fl, &blob, &again);
            CHECK(again.status == LU_NEEDED);
            CHECK(lu_write(&fl, &blob, &again));
            slots_scan(mem, &now);
            CHECK(now.slot[p.target].valid && now.slot[p.target].version == c->blob_v);
        }
        cut_cases++;
        if (!was_cut) break;  // finished inside the budget: every step has been cut once
    }
}

// Review C9: after a rollback boot (F2) through the older slot, the slot that started this boot is never written: the
// next loader goes over the newer, rolled-back one. Without the loader's word (an older loader) nothing changes.
static void rollback(void) {
    uint32_t len = 5000;
    struct lu_flash from_a = fl, from_b = fl;
    from_a.booted = LU_BOOTED_A;
    from_b.booted = LU_BOOTED_B;
    struct lu_plan p;
    // A 9 good, B 10 bad, started through A: the same loader 10 again changes nothing
    setup(9, 10, len);
    make_blob(len, 10);
    memcpy(before, mem, sizeof mem);
    lu_plan(&from_a, &blob, &p);
    CHECK(p.status == LU_CURRENT);
    CHECK(!lu_write(&from_a, &blob, &p) && memcmp(mem, before, sizeof mem) == 0);
    // loader 11 goes over B, the bad one, and A stays
    make_blob(len, 11);
    lu_plan(&from_a, &blob, &p);
    CHECK(p.status == LU_NEEDED && p.target == 1);
    CHECK(lu_write(&from_a, &blob, &p) && others_untouched(1));
    struct slots s;
    slots_scan(mem, &s);
    CHECK(s.slot[0].valid && s.slot[0].version == 9 && s.slot[1].valid && s.slot[1].version == 11 && s.active == 1);
    lu_plan(&from_a, &blob, &p);
    CHECK(p.status == LU_CURRENT);
    // the same with the slots the other way round: B 9 good, A 10 bad, started through B
    setup(10, 9, len);
    make_blob(len, 11);
    memcpy(before, mem, sizeof mem);
    lu_plan(&from_b, &blob, &p);
    CHECK(p.status == LU_NEEDED && p.target == 0);
    CHECK(lu_write(&from_b, &blob, &p) && others_untouched(0));
    // a plan that names the slot that started this boot is refused, even when it is not the active one
    setup(9, 10, len);
    make_blob(len, 11);
    memcpy(before, mem, sizeof mem);
    lu_plan(&from_a, &blob, &p);
    p.target = 0;
    CHECK(!lu_write(&from_a, &blob, &p) && memcmp(mem, before, sizeof mem) == 0);
    // the normal boot through the newer slot: as without the word (the older slot stays the spare)
    setup(9, 10, len);
    make_blob(len, 10);
    lu_plan(&from_b, &blob, &p);
    CHECK(p.status == LU_CURRENT);
    make_blob(len, 11);
    lu_plan(&from_b, &blob, &p);
    CHECK(p.status == LU_NEEDED && p.target == 0);
    // an older loader passes no word: today's rule, the slot that is not active
    lu_plan(&fl, &blob, &p);
    CHECK(fl.booted == LU_BOOTED_UNKNOWN && p.status == LU_NEEDED && p.target == 0);
}

int main(void) {
    for (int pass = 0; pass < 2; pass++) {  // slot B's image as it is, then rebuilt from the patch
        patched_mode = pass;
        plain();
        refusals();
        rollback();
        for (unsigned i = 0; i < sizeof scenarios / sizeof scenarios[0]; i++) {
            if (scenarios[i].target < 0) continue;
            power_cuts(&scenarios[i], 2600, 1);     // two pages, a partial last one: every step
            power_cuts(&scenarios[i], 4096, 37);    // exactly two pages
            power_cuts(&scenarios[i], SLOT_IMAGE_MAX, 997);  // the largest image: spread over its pages
        }
    }
    CHECK(cut_cases > 10000);
    CHECK(violations == 0);
    printf("%s (%d cut cases)\n", fails ? "loader_update: FAILED" : "loader_update: OK", cut_cases);
    return fails != 0;
}
