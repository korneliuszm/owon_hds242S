#include "refs.h"

#include <string.h>

#include "crc32.h"
#include "dataflash.h"

// A sector: a 32-byte header at +0 (programmed last), the points from +0x100
#define HDR_LEN 32U
#define DATA_AT 0x100U
#define USED (DATA_AT + REF_POINTS)  // the bytes a save programs: a blank check reads these
#define MAGIC 0x4645524FU            // "OREF"
#define KIND_EMPTY 0U
#define KIND_TRACE 1U
#define ERASE_TRIES 3U

enum spare { SP_UNKNOWN, SP_ERASING, SP_BLANK, SP_FAILED };

static struct {
    bool chip;
    uint32_t seq, sig;
    struct {
        uint8_t cur;  // the sector in use, 0 or 1; the other is the spare
        bool trace;
        uint8_t spare, tries;
        struct ref_info info;
    } r[REF_SLOTS];
} R;

static uint32_t sector(unsigned n, unsigned k) { return DF_REF_BASE + (2U * n + k) * DF_SECTOR; }

static uint32_t get32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void encode(uint8_t *h, uint8_t kind, const struct ref_info *i, uint32_t data_crc) {
    memset(h, 0, HDR_LEN);
    put32(h, MAGIC);
    put32(h + 4, i->seq);
    h[8] = kind;
    h[9] = i->ch, h[10] = i->range, h[11] = i->probe, h[12] = i->timebase;
    h[14] = (uint8_t)i->pos, h[15] = (uint8_t)((uint16_t)i->pos >> 8);
    put32(h + 16, (uint32_t)i->hoff);
    h[24] = (uint8_t)i->tb_fine, h[25] = (uint8_t)(i->tb_fine >> 8);
    h[26] = (uint8_t)i->v_fine, h[27] = (uint8_t)(i->v_fine >> 8);
    put32(h + 20, data_crc);
    put32(h + 28, crc32(0, h, 28));
}

static uint32_t data_crc(uint32_t base) {
    uint8_t b[120];
    uint32_t c = 0;
    for (unsigned off = 0; off < REF_POINTS; off += sizeof b) {
        df_read(base + DATA_AT + off, b, sizeof b);
        c = crc32(c, b, sizeof b);
    }
    return c;
}
_Static_assert(REF_POINTS % 120U == 0, "whole chunks");

// A sector's header, checked (a trace's points too); false when it holds none
static bool decode(uint32_t base, uint8_t *kind, struct ref_info *i) {
    uint8_t h[HDR_LEN];
    df_read(base, h, sizeof h);
    if (get32(h) != MAGIC || get32(h + 28) != crc32(0, h, 28) || h[8] > KIND_TRACE) return false;
    *kind = h[8];
    *i = (struct ref_info){get32(h + 4), h[9], h[10], h[11], h[12], (int16_t)(h[14] | h[15] << 8), (int32_t)get32(h + 16),
                           (uint16_t)(h[24] | h[25] << 8), (uint16_t)(h[26] | h[27] << 8)};
    if (*kind == KIND_TRACE && (i->ch < 1 || i->ch > 2 || data_crc(base) != get32(h + 20))) return false;
    return true;
}

void refs_init(void) {
    memset(&R, 0, sizeof R);
    R.chip = df_info()->state == DF_READY;
    if (!R.chip) return;
    for (unsigned n = 0; n < REF_SLOTS; n++) {
        uint8_t kind[2];
        struct ref_info in[2];
        bool ok[2];
        for (unsigned k = 0; k < 2; k++) ok[k] = decode(sector(n, k), &kind[k], &in[k]);
        // the newer valid one; with none, sector 1 stands as "in use" and sector 0 is the spare
        unsigned cur = ok[0] && (!ok[1] || in[0].seq > in[1].seq) ? 0 : 1;
        R.r[n].cur = (uint8_t)cur;
        if (ok[cur]) {
            R.r[n].trace = kind[cur] == KIND_TRACE;
            R.r[n].info = in[cur];
            if (in[cur].seq > R.seq) R.seq = in[cur].seq;
        }
        if (ok[!cur] && in[!cur].seq > R.seq) R.seq = in[!cur].seq;
    }
}

bool refs_valid(unsigned n) { return n < REF_SLOTS && R.r[n].trace; }

bool refs_info(unsigned n, struct ref_info *i) {
    if (!refs_valid(n)) return false;
    *i = R.r[n].info;
    return true;
}

static enum ref_result write(unsigned n, uint8_t kind, const struct ref_info *info, const int8_t *pts) {
    if (!R.chip || n >= REF_SLOTS) return REF_NO_CHIP;
    if (R.r[n].spare != SP_BLANK || df_busy()) return REF_BUSY;
    unsigned k = !R.r[n].cur;
    uint32_t base = sector(n, k);
    struct ref_info i = *info;
    i.seq = R.seq + 1U;
    uint8_t h[HDR_LEN];
    R.r[n].spare = SP_UNKNOWN;  // programmed now: checked again before any later use
    if (kind == KIND_TRACE && !df_program(base + DATA_AT, pts, REF_POINTS)) return REF_FAILED;
    encode(h, kind, &i, kind == KIND_TRACE ? crc32(0, pts, REF_POINTS) : 0);
    if (!df_program(base, h, sizeof h)) return REF_FAILED;
    R.seq = i.seq;
    R.sig++;
    R.r[n].cur = (uint8_t)k;
    R.r[n].trace = kind == KIND_TRACE;
    R.r[n].info = i;
    R.r[n].tries = 0;
    return REF_OK;
}

enum ref_result refs_save(unsigned n, const struct ref_info *i, const int8_t *pts) { return write(n, KIND_TRACE, i, pts); }

enum ref_result refs_clear(unsigned n) {
    if (n < REF_SLOTS && R.chip && !R.r[n].trace) return REF_OK;
    struct ref_info none = {0};
    return write(n, KIND_EMPTY, &none, NULL);
}

bool refs_read(unsigned n, unsigned off, int8_t *buf, unsigned len) {
    if (!refs_valid(n) || off > REF_POINTS || len > REF_POINTS - off || df_busy()) return false;
    df_read(sector(n, R.r[n].cur) + DATA_AT + off, buf, len);
    return true;
}

bool refs_active(void) {
    for (unsigned n = 0; R.chip && n < REF_SLOTS; n++) {
        if (R.r[n].spare == SP_UNKNOWN || R.r[n].spare == SP_ERASING) return true;
    }
    return false;
}

static bool blank(uint32_t base) {
    uint8_t b[64];
    for (unsigned off = 0; off < USED; off += sizeof b) {
        unsigned m = USED - off < sizeof b ? USED - off : sizeof b;
        df_read(base + off, b, m);
        for (unsigned j = 0; j < m; j++) {
            if (b[j] != 0xFFU) return false;
        }
    }
    return true;
}

void refs_poll(bool may_erase) {
    if (!R.chip || df_busy()) return;
    for (unsigned n = 0; n < REF_SLOTS; n++) {
        uint8_t *sp = &R.r[n].spare;
        if (*sp == SP_ERASING) {
            *sp = SP_UNKNOWN;  // done: checked below
        }
        if (*sp != SP_UNKNOWN) continue;
        uint32_t base = sector(n, !R.r[n].cur);
        if (blank(base)) {
            *sp = SP_BLANK;
            R.r[n].tries = 0;
        } else if (!may_erase) {
            return;
        } else if (R.r[n].tries >= ERASE_TRIES || !df_erase_start(base)) {
            *sp = SP_FAILED;  // a chip that won't erase there: this reference takes no more saves
        } else {
            R.r[n].tries++;
            *sp = SP_ERASING;
        }
        return;  // one step a pass
    }
}

uint32_t refs_signature(void) { return R.sig; }
