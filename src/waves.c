#include "waves.h"

#include <string.h>

#include "crc32.h"
#include "dataflash.h"
#include "hot.h"

#define SLOTS DF_WAVE_SLOTS
#define HDR_MAGIC 0x5657534FU  // "OSWV"
#define HDR_VERSION 1U
#define HDR_LEN 64U
#define HDR_CRC_AT 60U
#define DATA_AT DF_PAGE
#define WRITE_STEP (2U * DF_PAGE)  // bytes programmed a pass, as shots.c
#define BLANK_STEP 2048U

_Static_assert(DATA_AT + 2U * WAVE_LEN_MAX <= DF_WAVE_SLOT_BYTES, "both channels fit a slot");

enum phase { PH_IDLE, PH_PREP, PH_PROG, PH_HEAD };

static struct {
    int (*read)(int ch, int8_t *dst, unsigned n);
    int8_t *buf;
    bool chip, want, ready, erasing, tried, have_ch;
    enum phase ph;
    uint32_t wseq[SLOTS], seq[SLOTS], ms[SLOTS];  // wseq 0: no record in the slot
    uint8_t target, sec, c;  // c: the stored channel being programmed (0 the first)
    uint16_t at;
    uint32_t done, crc, sig;
    struct wave_meta m;
} W;

static uint32_t slot_base(unsigned s) { return DF_WAVE_BASE + s * DF_WAVE_SLOT_BYTES; }
static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t fbits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}
static float bitsf(uint32_t u) {
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static unsigned nch(uint8_t mask) { return (mask & 1U) + (mask >> 1 & 1U); }

static bool hdr_parse(const uint8_t *h, struct wave_meta *m, uint32_t *wseq) {
    if (rd32(h) != HDR_MAGIC || rd32(h + 4) != HDR_VERSION || rd32(h + HDR_CRC_AT) != crc32(0, h, HDR_CRC_AT)) return false;
    *wseq = rd32(h + 8);
    m->seq = rd32(h + 12);
    m->ms = rd32(h + 16);
    m->chmask = h[20];
    m->len = rd32(h + 24);
    m->rate = bitsf(rd32(h + 28));
    m->trig = bitsf(rd32(h + 32));
    m->vdiv[0] = bitsf(rd32(h + 36));
    m->vdiv[1] = bitsf(rd32(h + 40));
    m->pos[0] = (int16_t)(rd32(h + 44) & 0xFFFFU);
    m->pos[1] = (int16_t)(rd32(h + 44) >> 16);
    m->when = rd32(h + 52);
    return *wseq != 0 && m->chmask >= 1U && m->chmask <= 3U && m->len >= 1U && m->len <= WAVE_LEN_MAX;
}

static void hdr_build(uint8_t *h, uint32_t wseq) {
    memset(h, 0, HDR_LEN);
    wr32(h, HDR_MAGIC);
    wr32(h + 4, HDR_VERSION);
    wr32(h + 8, wseq);
    wr32(h + 12, W.m.seq);
    wr32(h + 16, W.m.ms);
    h[20] = W.m.chmask;
    wr32(h + 24, W.m.len);
    wr32(h + 28, fbits(W.m.rate));
    wr32(h + 32, fbits(W.m.trig));
    wr32(h + 36, fbits(W.m.vdiv[0]));
    wr32(h + 40, fbits(W.m.vdiv[1]));
    wr32(h + 44, (uint16_t)W.m.pos[0] | (uint32_t)(uint16_t)W.m.pos[1] << 16);
    wr32(h + 48, W.crc);
    wr32(h + 52, W.m.when);
    wr32(h + HDR_CRC_AT, crc32(0, h, HDR_CRC_AT));
}

static uint32_t max_wseq(void) {
    uint32_t m = 0;
    for (unsigned i = 0; i < SLOTS; i++) {
        if (W.wseq[i] > m) m = W.wseq[i];
    }
    return m;
}

static unsigned next_slot(void) {  // after the newest record (slot 0 when there is none)
    unsigned newest = SLOTS - 1U;
    uint32_t best = 0;
    for (unsigned i = 0; i < SLOTS; i++) {
        if (W.wseq[i] > best) {
            best = W.wseq[i];
            newest = i;
        }
    }
    return (newest + 1U) % SLOTS;
}

static void prep_begin(void) {
    W.target = (uint8_t)next_slot();
    if (W.wseq[W.target]) W.sig++;
    W.wseq[W.target] = 0;  // from here the slot holds no record
    W.sec = 0;
    W.at = 0;
    W.erasing = W.tried = W.ready = false;
    W.ph = PH_PREP;
}

// One small step: 0 going on, 1 the slot is blank, -1 failed
static int prep_step(void) {
    uint32_t base = slot_base(W.target) + W.sec * DF_SECTOR;
    if (W.erasing) {
        W.erasing = false;
        W.at = 0;
    }
    uint8_t b[128];
    uint32_t end = W.at + BLANK_STEP < DF_SECTOR ? W.at + BLANK_STEP : DF_SECTOR;
    while (W.at < end) {
        df_read(base + W.at, b, sizeof b);
        for (unsigned i = 0; i < sizeof b; i++) {
            if (b[i] == 0xFFU) continue;
            if (W.tried || !df_erase_start(base)) return -1;
            W.tried = W.erasing = true;
            return 0;
        }
        W.at = (uint16_t)(W.at + sizeof b);
    }
    W.sec++;
    W.at = 0;
    W.tried = false;
    return W.sec == DF_WAVE_SLOT_SECTORS ? 1 : 0;
}

SLOW void waves_init(int (*read)(int ch, int8_t *dst, unsigned n), int8_t *buf) {
    memset(&W, 0, sizeof W);
    W.read = read;
    W.buf = buf;
    W.chip = df_info()->state == DF_READY;
    if (!W.chip) return;
    for (unsigned i = 0; i < SLOTS; i++) {
        uint8_t h[HDR_LEN];
        struct wave_meta m;
        df_read(slot_base(i), h, sizeof h);
        if (hdr_parse(h, &m, &W.wseq[i])) {
            W.seq[i] = m.seq;
            W.ms[i] = m.ms;
        } else {
            W.wseq[i] = 0;
        }
    }
    prep_begin();
}

SLOW bool waves_request(const struct wave_meta *m) {
    if (!W.chip || W.want || !m->chmask || m->chmask > 3U || !m->len || m->len > WAVE_LEN_MAX) return false;
    W.m = *m;
    W.want = true;
    W.have_ch = false;
    W.c = 0;
    if (W.ph == PH_IDLE && !W.ready) prep_begin();
    return true;
}

static void drop(void) {
    W.want = false;
    if (W.ph == PH_PROG || W.ph == PH_HEAD) prep_begin();  // pages of it may be programmed
}

// The C-th stored channel: 1 or 2
static int channel(unsigned c) { return c == 0 ? ((W.m.chmask & 1U) ? 1 : 2) : 2; }

static void prog_poll(bool may_read) {
    if (!W.have_ch) {
        if (!may_read) return;
        if (W.read(channel(W.c), W.buf, W.m.len) != (int)W.m.len) return drop();
        W.have_ch = true;
        W.done = 0;
        W.crc = crc32(W.crc, (const uint8_t *)W.buf, W.m.len);
        return;
    }
    uint32_t n = W.m.len - W.done < WRITE_STEP ? W.m.len - W.done : WRITE_STEP;
    uint32_t at = slot_base(W.target) + DATA_AT + W.c * W.m.len + W.done;
    if (!df_program(at, W.buf + W.done, n)) return drop();
    W.done += n;
    if (W.done < W.m.len) return;
    W.have_ch = false;
    if (++W.c == nch(W.m.chmask)) W.ph = PH_HEAD;
}

void waves_poll(bool may_read, bool cancel) {
    if (!W.chip) return;
    if (cancel && W.want) drop();
    if (df_busy()) return;
    switch (W.ph) {
    case PH_PREP: {
        int r = prep_step();
        if (r < 0) {
            W.ph = PH_IDLE;  // a slot that won't erase: no record this time
            W.want = false;
        } else if (r > 0) {
            W.ready = true;
            W.ph = PH_IDLE;
        }
        break;
    }
    case PH_PROG: prog_poll(may_read); break;
    case PH_HEAD: {
        uint8_t h[HDR_LEN];
        uint32_t ws = max_wseq() + 1U;
        hdr_build(h, ws);
        if (!df_program(slot_base(W.target), h, sizeof h)) return drop();
        W.wseq[W.target] = ws;
        W.seq[W.target] = W.m.seq;
        W.ms[W.target] = W.m.ms;
        W.want = false;
        W.sig++;
        prep_begin();
        break;
    }
    default: break;
    }
    if (W.ph == PH_IDLE && W.want && W.ready && may_read) {
        W.ph = PH_PROG;
        W.ready = false;
        W.crc = 0;
    }
}

bool waves_busy(void) { return W.want; }
bool waves_active(void) { return W.chip && W.ph != PH_IDLE; }
bool waves_waiting(void) { return W.want && W.ph != PH_PROG && W.ph != PH_HEAD; }

bool waves_find(uint32_t seq, uint32_t ms, struct wave_meta *m, unsigned *slot) {
    for (unsigned i = 0; i < SLOTS; i++) {
        if (!W.wseq[i] || W.seq[i] != seq || W.ms[i] != ms) continue;
        uint8_t h[HDR_LEN];
        uint32_t ws;
        df_read(slot_base(i), h, sizeof h);
        if (!hdr_parse(h, m, &ws) || ws != W.wseq[i]) return false;
        *slot = i;
        return true;
    }
    return false;
}

bool waves_read(unsigned slot, const struct wave_meta *m, unsigned c, uint32_t off, int8_t *dst, uint32_t n) {
    if (slot >= SLOTS || !W.wseq[slot] || W.seq[slot] != m->seq || W.ms[slot] != m->ms || c >= nch(m->chmask) ||
        off > m->len || n > m->len - off) {
        return false;
    }
    df_read(slot_base(slot) + DATA_AT + c * m->len + off, dst, n);
    return true;
}

uint32_t waves_signature(void) { return W.sig; }
