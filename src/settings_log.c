#include "settings_log.h"

#include <string.h>

#include "crc32.h"

#define REC_MAX (SLOG_HEADER + SLOG_MAX + 4U)
#define CHUNK 32U  // bytes read at a time: small buffers, the stack under a settings write stays short
#define UNKNOWN 0xFFFFFFFFU  // free_at of a unit the scan did not look at

static uint32_t rd32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t rec_size(uint32_t len) { return SLOG_HEADER + ((len + 3U) & ~3U) + 4U; }

static bool erase_ahead = true;  // false during slog_write

static uint32_t units_of(const struct slog_flash *f) { return f->units ? f->units : 2U; }

static uint32_t unit_addr(const struct slog_flash *f, uint32_t u) { return f->addr + u * f->page; }

static void rd(const struct slog_flash *f, uint32_t u, uint32_t off, void *buf, size_t n) {
    if (f->read) f->read(unit_addr(f, u) + off, buf, n);
    else memcpy(buf, f->mem + u * f->page + off, n);
}

static bool erased(const uint8_t *p, uint32_t n) {
    while (n--) {
        if (*p++ != 0xFFU) return false;
    }
    return true;
}

// Unit U from OFF to its end reads as erased
static bool region_erased(const struct slog_flash *f, uint32_t u, uint32_t off) {
    uint8_t b[CHUNK];
    while (off < f->page) {
        uint32_t n = f->page - off < sizeof b ? f->page - off : (uint32_t)sizeof b;
        rd(f, u, off, b, n);
        if (!erased(b, n)) return false;
        off += n;
    }
    return true;
}

struct scan {
    int best;             // unit of the newest valid record, -1 none
    uint32_t best_off, best_seq;
    bool any_hdr;         // some record header was seen, torn or not (ring only)
    uint32_t max_seq;     // the highest sequence any such header claims
    uint32_t free_at[SLOG_UNITS_MAX];  // where the next record goes; the page size when full or damaged; UNKNOWN: not scanned
};

static void note_seq(struct scan *s, uint32_t seq) {
    if (!s->any_hdr || (int32_t)(seq - s->max_seq) > 0) s->max_seq = seq;
    s->any_hdr = true;
}

static uint32_t crc_of(const struct slog_flash *f, uint32_t u, uint32_t off, uint32_t size) {
    uint8_t b[CHUNK];
    uint32_t crc = 0;
    for (uint32_t pos = 0; pos < size;) {
        uint32_t n = size - pos < CHUNK ? size - pos : CHUNK;
        rd(f, u, off + pos, b, n);
        crc = crc32(crc, b, n);
        pos += n;
    }
    return crc;
}

// CRC-32 of the SIZE-4 bytes of the record at OFF, against the four after them
static bool record_ok(const struct slog_flash *f, uint32_t u, uint32_t off, uint32_t size) {
    uint8_t b[4];
    rd(f, u, off + size - 4U, b, sizeof b);
    return crc_of(f, u, off, size - 4U) == rd32(b);
}

// Walks one unit's records (a torn record with an intact header is skipped)
static void walk(const struct slog_flash *f, uint32_t u, struct scan *s) {
    uint8_t h[SLOG_HEADER];
    s->free_at[u] = f->page;
    for (uint32_t off = 0; off + SLOG_HEADER + 4U <= f->page;) {
        rd(f, u, off, h, sizeof h);
        uint32_t magic = rd32(h);
        if (magic == 0xFFFFFFFFU) {
            if (region_erased(f, u, off)) s->free_at[u] = off;  // else damaged: written to only after an erase
            break;
        }
        uint32_t len = h[10] | (uint32_t)h[11] << 8, size = rec_size(len);
        if (magic != SLOG_MAGIC || len > SLOG_MAX || size > f->page - off) break;  // damaged: nothing past it
        uint32_t seq = rd32(h + 4);
        note_seq(s, seq);
        if (record_ok(f, u, off, size) && (s->best < 0 || (int32_t)(seq - s->best_seq) > 0)) {
            s->best = (int)u;
            s->best_off = off;
            s->best_seq = seq;
        }
        off += size;
    }
}

// Two units: both walked. A ring: only the two whose first record has the highest sequence (one reads 12 bytes of
// each unit instead of all of them); the newest record is in the newest of them unless that one is all torn.
static __attribute__((noinline)) void scan(const struct slog_flash *f, struct scan *s) {
    uint32_t n = units_of(f);
    s->best = -1;
    s->best_off = s->best_seq = 0;
    s->any_hdr = false;
    s->max_seq = 0;
    for (uint32_t u = 0; u < SLOG_UNITS_MAX; u++) s->free_at[u] = UNKNOWN;
    if (n <= 2U) {
        for (uint32_t u = 0; u < n; u++) walk(f, u, s);
        return;
    }
    uint32_t first[SLOG_UNITS_MAX];
    uint16_t first_len[SLOG_UNITS_MAX];
    bool has[SLOG_UNITS_MAX];
    for (uint32_t u = 0; u < n; u++) {
        uint8_t h[SLOG_HEADER];
        rd(f, u, 0, h, sizeof h);
        first_len[u] = (uint16_t)(h[10] | h[11] << 8);
        has[u] = rd32(h) == SLOG_MAGIC && first_len[u] <= SLOG_MAX;
        first[u] = rd32(h + 4);
        if (has[u]) note_seq(s, first[u]);
    }
    // When both units' first records are intact (their order is sure), the newest unit's newest record wins: builds
    // with SLOG_MAX 128 number past only the short records, so after a downgrade the older unit can hold higher
    // numbers written before it (the same result otherwise)
    int keep = -1;
    uint32_t keep_off = 0, keep_seq = 0;
    bool ordered = true;
    for (int pick = 0; pick < 2; pick++) {
        int top = -1;
        for (uint32_t u = 0; u < n; u++) {
            if (has[u] && (top < 0 || (int32_t)(first[u] - first[top]) > 0)) top = (int)u;
        }
        if (top < 0) break;
        has[top] = false;
        walk(f, (uint32_t)top, s);
        uint32_t size0 = rec_size(first_len[top]);
        ordered = ordered && size0 <= f->page && record_ok(f, (uint32_t)top, 0, size0);
        if (pick == 0 && s->best >= 0) keep = s->best, keep_off = s->best_off, keep_seq = s->best_seq;
    }
    if (keep >= 0 && ordered) s->best = keep, s->best_off = keep_off, s->best_seq = keep_seq;
}

struct newest {
    uint32_t unit, off;
    uint16_t version, len;
};

static bool find_newest(const struct slog_flash *f, struct newest *n) {
    struct scan s;
    scan(f, &s);
    if (s.best < 0) return false;
    uint8_t h[SLOG_HEADER];
    n->unit = (uint32_t)s.best;
    n->off = s.best_off;
    rd(f, n->unit, n->off, h, sizeof h);
    n->version = (uint16_t)(h[8] | h[9] << 8);
    n->len = (uint16_t)(h[10] | h[11] << 8);
    return true;
}

// The first COUNT payload bytes of the newest record, straight into the caller's buffer
static void payload(const struct slog_flash *f, const struct newest *n, void *out, uint16_t count) {
    rd(f, n->unit, n->off + SLOG_HEADER, out, count);
}

bool slog_read(const struct slog_flash *f, uint16_t version, void *out, uint16_t len) {
    struct newest n;
    if (!find_newest(f, &n) || n.version != version || n.len != len) return false;
    payload(f, &n, out, len);
    return true;
}

uint16_t slog_newest_len(const struct slog_flash *f, uint16_t version) {
    struct newest n;
    return find_newest(f, &n) && n.version == version ? n.len : 0;
}

bool slog_read_any(const struct slog_flash *f, uint16_t version, void *out, uint16_t cap, uint16_t *len) {
    struct newest n;
    if (!find_newest(f, &n) || n.version != version) return false;
    payload(f, &n, out, n.len < cap ? n.len : cap);
    *len = n.len;
    return true;
}

bool slog_newest_sum(const struct slog_flash *f, uint16_t *version, uint16_t *len, uint32_t *crc) {
    struct newest n;
    if (!find_newest(f, &n)) return false;
    *version = n.version;
    *len = n.len;
    *crc = crc_of(f, n.unit, n.off + SLOG_HEADER, n.len);
    return true;
}

int slog_merge(void *dst, const void *defaults, uint16_t total, const struct slog_block *blocks, int n, const void *rec,
               uint16_t len) {
    uint8_t *d = dst;
    const uint8_t *r = rec;
    memcpy(d, defaults, total);
    int taken = 0;
    uint16_t start = 0;
    for (int i = 0; i < n; i++) {
        uint16_t end = blocks[i].end;
        if (end > len || end > total) break;  // a block is taken whole or not at all
        memcpy(d + start, r + start, (size_t)(end - start));
        if (blocks[i].valid && !blocks[i].valid(d + start)) {
            if (i == 0) return -1;
            memcpy(d + start, (const uint8_t *)defaults + start, (size_t)(end - start));
        } else {
            taken++;
        }
        start = end;
    }
    return taken ? taken : -1;
}

// First unit that reads erased, or -1
static int first_blank(const struct slog_flash *f, uint32_t n) {
    for (uint32_t u = 0; u < n; u++) {
        if (region_erased(f, u, 0)) return (int)u;
    }
    return -1;
}

// With no valid record a ring starts in its first blank unit (0 if none: erased before use); else after the newest's
static uint32_t ring_target(const struct slog_flash *f, const struct scan *s, uint32_t n, bool *blank) {
    if (s->best >= 0) {
        uint32_t nx = ((uint32_t)s->best + 1U) % n;
        *blank = region_erased(f, nx, 0);
        return nx;
    }
    int b = first_blank(f, n);
    *blank = b >= 0;
    return b >= 0 ? (uint32_t)b : 0U;
}

bool slog_write_erases(const struct slog_flash *f, uint16_t len) {
    struct scan s;
    scan(f, &s);
    uint32_t n = units_of(f), size = rec_size(len);
    if (n <= 2U) {
        int act = s.best < 0 ? 0 : s.best;
        return s.free_at[act] > f->page - size;
    }
    if (s.best >= 0 && s.free_at[s.best] <= f->page - size) return false;
    bool blank;
    ring_target(f, &s, n, &blank);
    return !blank;
}

// A record in the pieces it is programmed in, so that none needs a buffer of SLOG_MAX on the stack. The header goes
// first: a cut later leaves a torn record, which the scan skips by its length.
struct rec {
    uint8_t head[SLOG_HEADER];
    const uint8_t *data;
    uint32_t words;   // payload bytes in whole words, programmed from DATA
    uint8_t tail[8];  // the rest padded to a word, then the CRC
    uint32_t ntail;
};

static bool put(const struct slog_flash *f, uint32_t addr, const struct rec *r) {
    return f->program(addr, r->head, SLOG_HEADER) &&
           (!r->words || f->program(addr + SLOG_HEADER, r->data, r->words)) &&
           f->program(addr + SLOG_HEADER + r->words, r->tail, r->ntail);
}

static enum slog_result pair_write(const struct slog_flash *f, const struct scan *s, const struct rec *rec, uint32_t size) {
    int act = s->best < 0 ? 0 : s->best, other = 1 - act;
    uint32_t act_addr = unit_addr(f, (uint32_t)act), other_addr = unit_addr(f, (uint32_t)other);
    if (s->free_at[act] <= f->page - size && put(f, act_addr + s->free_at[act], rec)) return SLOG_OK;
    // Full or damaged: the other page, erased first unless blank; the old page goes only after the new record
    if (s->free_at[other] != 0 && !f->erase(other_addr)) return SLOG_FAILED;
    if (!put(f, other_addr, rec)) return SLOG_FAILED;
    f->erase(act_addr);  // a failure here costs only room: its records are older
    return SLOG_OK;
}

static enum slog_result ring_write(const struct slog_flash *f, const struct scan *s, const struct rec *rec, uint32_t size) {
    uint32_t n = units_of(f), u, off;
    if (s->best >= 0 && s->free_at[s->best] <= f->page - size) {
        u = (uint32_t)s->best;
        off = s->free_at[u];
    } else {
        bool blank;
        u = ring_target(f, s, n, &blank);
        off = 0;
        if (!blank) {  // the oldest unit, erased only now (ahead of need, below, when the previous write saw it coming)
            if (f->erase_start) return f->erase_start(unit_addr(f, u)) ? SLOG_BUSY : SLOG_FAILED;
            if (!f->erase(unit_addr(f, u))) return SLOG_FAILED;
        }
    }
    if (!put(f, unit_addr(f, u) + off, rec)) return SLOG_FAILED;
    if (f->erase_start && erase_ahead && f->page - (off + size) < REC_MAX) {  // the next write may change unit: have it ready
        uint32_t nx = (u + 1U) % n;
        if (!region_erased(f, nx, 0)) f->erase_start(unit_addr(f, nx));  // a failure shows at the next write
    }
    return SLOG_OK;
}

// Builds the record and writes it where the scan says (a separate frame: the scan's buffers are gone by now)
static __attribute__((noinline)) enum slog_result plan_write(const struct slog_flash *f, const struct scan *s,
                                                             uint16_t version, const void *data, uint16_t len) {
    struct rec r = {.data = data, .words = len & ~3U};
    uint32_t size = rec_size(len), rest = len & 3U;
    wr32(r.head, SLOG_MAGIC);
    // A ring numbers past every header it holds, a torn record's too: else a new record could tie with the first
    // record of an older unit and not be among the two newest
    wr32(r.head + 4, units_of(f) > 2U ? (s->any_hdr ? s->max_seq + 1U : 1U) : (s->best < 0 ? 1U : s->best_seq + 1U));
    r.head[8] = (uint8_t)version;
    r.head[9] = (uint8_t)(version >> 8);
    r.head[10] = (uint8_t)len;
    r.head[11] = (uint8_t)(len >> 8);
    if (rest) memcpy(r.tail, r.data + r.words, rest);
    uint32_t pad = rest ? 4U : 0U;
    uint32_t crc = crc32(crc32(0, r.head, SLOG_HEADER), r.data, r.words);
    wr32(r.tail + pad, crc32(crc, r.tail, pad));
    r.ntail = pad + 4U;
    return units_of(f) <= 2U ? pair_write(f, s, &r, size) : ring_write(f, s, &r, size);
}

enum slog_result slog_try_write(const struct slog_flash *f, uint16_t version, const void *data, uint16_t len) {
    if (len > SLOG_MAX) return SLOG_FAILED;
    if (f->busy && f->busy()) return SLOG_BUSY;  // a unit is being erased: neither read nor write meanwhile
    struct scan s;
    scan(f, &s);
    return plan_write(f, &s, version, data, len);
}

// The waited write is the power-off flush: no erase ahead, which the power going would cut (review P9); the next
// write erases the unit when it gets there
bool slog_write(const struct slog_flash *f, uint16_t version, const void *data, uint16_t len) {
    erase_ahead = false;
    bool ok = false;
    for (int i = 0; i < 8; i++) {  // an erase started by one pass is waited for before the next
        enum slog_result r = slog_try_write(f, version, data, len);
        if (r != SLOG_BUSY) {
            ok = r == SLOG_OK;
            break;
        }
        while (f->busy && f->busy()) {
        }
    }
    erase_ahead = true;
    return ok;
}
