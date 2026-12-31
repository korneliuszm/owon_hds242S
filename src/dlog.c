#include "dlog.h"

#include <string.h>

#include "clock.h"
#include "crc32.h"
#include "dataflash.h"

#define N DF_DLOG_SECTORS
#define TAG_MAGIC 0x4C44534FU  // "OSDL"
#define BLANK_STEP 2048U       // bytes checked blank a pass
#define STAGE 3072U            // the RAM queue
#define FLUSH_BYTES 128U       // program once this much waits ...
#define FLUSH_MS 250U          // ... or the oldest has waited this long
#define CHUNK 256U             // one program: records up to a page

_Static_assert(DLOG_TAG_LEN + DLOG_DATA_LEN == DF_SECTOR, "a sector holds its tag and records");
_Static_assert(DLOG_FRAME_HEAD + DLOG_FRAME_MAX == DLOG_REC_MAX, "a frame record fits its length byte");

struct log {
    uint32_t session, k0, start;  // k0: the index in the log of its first kept sector
    uint16_t first, nsec;
    uint8_t proto, fmt;
};

static struct {
    bool chip, run, starting, prep, erasing, tried;
    unsigned n;  // logs; the running one is the last (a 9th until its first sector drops the oldest)
    struct log g[DLOG_LOGS + 1U];
    uint32_t next_session, sig;
    uint16_t head;      // where the next sector goes: after the newest
    uint16_t prep_sec;  // the sector being made blank
    uint16_t at;
    int32_t ready;      // the one known blank ahead (-1: none)
    uint16_t fill;      // bytes of records in the running log's last sector
    enum dlog_end end;
    uint8_t stage[STAGE];
    uint16_t s_head, s_n;
    uint32_t s_since;   // ms when the oldest queued byte arrived
    uint32_t now_ms;
    uint32_t (*us)(void);
    uint32_t clk_last;
    uint64_t clk_acc;
    // dead windows since the last record
    uint16_t d_n, d_lost, dropped;
    uint32_t d_sum, d_max;
    uint64_t d_t;
    struct dlog_stats st;
} L;

static uint32_t sector_addr(uint32_t idx) { return DF_DLOG_BASE + idx * DF_SECTOR; }

static void wr(uint8_t *p, uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8U * i));
}
static uint64_t rd(const uint8_t *p, unsigned n) {
    uint64_t v = 0;
    for (unsigned i = 0; i < n; i++) v |= (uint64_t)p[i] << (8U * i);
    return v;
}

// --- time ------------------------------------------------------------------------------------------------

void dlog_set_clock(uint32_t (*us)(void)) { L.us = us; }

static void tick(void) {
    if (!L.us) return;
    uint32_t now = L.us();
    L.clk_acc += (uint32_t)(now - L.clk_last);
    L.clk_last = now;
}

uint64_t dlog_time(uint32_t stamp) {
    tick();
    return L.clk_acc + (uint64_t)(int64_t)(int32_t)(stamp - L.clk_last);
}

// --- the ring --------------------------------------------------------------------------------------------

static void drop(unsigned j) {
    memmove(&L.g[j], &L.g[j + 1U], (L.n - j - 1U) * sizeof L.g[0]);
    L.n--;
    L.sig++;
}

// Sector IDX is about to be erased: a stored log holding it loses it and every sector before it
static void evict(uint16_t idx) {
    for (unsigned j = 0; j < L.n; j++) {
        struct log *g = &L.g[j];
        if (L.run && j + 1U == L.n) continue;  // the running log never meets its own sectors (DLOG_SECTORS_MAX)
        uint32_t off = (idx + N - g->first) % N;
        if (off >= g->nsec) continue;
        if (off + 1U >= g->nsec) {
            drop(j--);
            continue;
        }
        g->first = (uint16_t)((g->first + off + 1U) % N);
        g->k0 += off + 1U;
        g->nsec = (uint16_t)(g->nsec - off - 1U);
    }
}

static void prep_begin(uint16_t idx) {
    L.prep = true;
    L.prep_sec = idx;
    L.at = 0;
    L.erasing = L.tried = false;
}

// One small step of making sector prep_sec blank: 0 going on, 1 blank, -1 failed
static int prep_step(void) {
    uint32_t base = sector_addr(L.prep_sec);
    if (L.erasing) {
        L.erasing = false;
        L.at = 0;
    }
    uint8_t b[128];
    uint32_t end = L.at + BLANK_STEP < DF_SECTOR ? L.at + BLANK_STEP : DF_SECTOR;
    while (L.at < end) {
        df_read(base + L.at, b, sizeof b);
        for (unsigned i = 0; i < sizeof b; i++) {
            if (b[i] == 0xFFU) continue;
            if (L.tried) return -1;
            evict(L.prep_sec);  // only now: a start given up before this changes nothing
            if (!df_erase_start(base)) return -1;
            L.tried = L.erasing = true;
            return 0;
        }
        L.at = (uint16_t)(L.at + sizeof b);
    }
    return L.at >= DF_SECTOR ? 1 : 0;
}

static void finish(enum dlog_end e) {
    if (L.run && L.g[L.n - 1U].nsec == 0) L.n--;  // never got a sector: not kept
    L.run = L.starting = L.prep = false;
    L.end = e;
    L.sig++;
}

// --- the RAM queue -----------------------------------------------------------------------------------------

static bool put(const uint8_t *rec, unsigned n) {
    if (!L.run || L.s_n + n > STAGE) return false;
    if (L.s_n == 0) L.s_since = L.now_ms;
    for (unsigned i = 0; i < n; i++) L.stage[(L.s_head + L.s_n + i) % STAGE] = rec[i];
    L.s_n = (uint16_t)(L.s_n + n);
    return true;
}

static void peek(unsigned off, uint8_t *dst, unsigned n) {
    for (unsigned i = 0; i < n; i++) dst[i] = L.stage[(L.s_head + off + i) % STAGE];
}

static void discard(unsigned n) {
    L.s_head = (uint16_t)((L.s_head + n) % STAGE);
    L.s_n = (uint16_t)(L.s_n - n);
    L.s_since = L.now_ms;
}

// Builds [len][type][body][check] from BODY (BN bytes after the type) and queues it
static bool emit(unsigned type, const uint8_t *body, unsigned bn) {
    uint8_t r[DLOG_REC_MAX];
    unsigned len = 2U + bn + 2U;
    if (len > DLOG_REC_MAX) return false;
    r[0] = (uint8_t)len;
    r[1] = (uint8_t)type;
    memcpy(r + 2, body, bn);
    wr(r + len - 2U, crc32(0, r, len - 2U), 2);
    return put(r, len);
}

// The dead windows gathered since the last record, as one GAP in front of the next
static void put_gap(void) {
    if (!L.d_n && !L.dropped) return;
    uint8_t b[24];
    b[0] = L.dropped ? DLOG_G_DROPPED : 0;
    wr(b + 1, L.d_t, 6);
    wr(b + 7, L.d_n, 2);
    wr(b + 9, L.d_sum, 4);
    wr(b + 13, L.d_max, 4);
    wr(b + 17, L.d_lost, 2);
    wr(b + 19, L.dropped, 2);
    if (!emit(DLOG_GAP, b, 21)) return;  // full: kept for the next try
    L.d_n = L.d_lost = L.dropped = 0;
    L.d_sum = L.d_max = 0;
}

bool dlog_frame(uint64_t t, unsigned flags, uint32_t dur_us, uint32_t baud, const uint8_t *data, unsigned n) {
    if (!L.run) return false;
    put_gap();
    uint8_t b[DLOG_REC_MAX];
    if (n > DLOG_FRAME_MAX) {
        n = DLOG_FRAME_MAX;
        flags |= DLOG_F_TRUNC;
    }
    b[0] = (uint8_t)flags;
    wr(b + 1, t, 6);
    wr(b + 7, dur_us > 0xFFFFFFU ? 0xFFFFFFU : dur_us, 3);
    wr(b + 10, baud > 0xFFFFFFU ? 0xFFFFFFU : baud, 3);
    memcpy(b + 13, data, n);
    if (!emit(DLOG_FRAME, b, 13U + n)) {
        L.st.dropped++;
        if (L.dropped < 0xFFFFU) L.dropped++;
        return false;
    }
    L.st.frames++;
    L.st.bytes += n;
    return true;
}

bool dlog_item(uint64_t t, unsigned proto, uint32_t dur_us, uint32_t value, unsigned flags) {
    if (!L.run) return false;
    put_gap();
    uint8_t b[16];
    b[0] = (uint8_t)proto;
    wr(b + 1, t, 6);
    wr(b + 7, dur_us > 0xFFFFFFU ? 0xFFFFFFU : dur_us, 3);
    wr(b + 10, value, 4);
    wr(b + 14, flags, 2);
    if (!emit(DLOG_ITEM, b, 16)) {
        L.st.dropped++;
        if (L.dropped < 0xFFFFU) L.dropped++;
        return false;
    }
    L.st.items++;
    return true;
}

void dlog_dead(uint64_t t, uint32_t dead_us, unsigned lost) {
    if (!L.run) return;
    if (!L.d_n) L.d_t = t;
    if (L.d_n < 0xFFFFU) L.d_n++;
    L.d_sum += dead_us;
    if (dead_us > L.d_max) L.d_max = dead_us;
    L.d_lost = (uint16_t)(L.d_lost + lost > 0xFFFFU ? 0xFFFFU : L.d_lost + lost);
    L.st.windows++;
    L.st.dead_us += dead_us;
}

void dlog_count_capture(void) { L.st.captures++; }

void dlog_stats(struct dlog_stats *s) {
    *s = L.st;
    s->sectors = L.n ? L.g[L.n - 1U].nsec : 0U;
}

// --- writing to the flash ------------------------------------------------------------------------------------

// The running log's next sector: its tag (needs the blank one that was made ready)
static bool open_sector(void) {
    struct log *g = &L.g[L.n - 1U];
    uint16_t idx = L.head;
    if (g->nsec >= DLOG_SECTORS_MAX) {
        finish(DLOG_END_FULL);
        return false;
    }
    if (L.ready != (int32_t)idx) return false;
    uint8_t tag[DLOG_TAG_LEN];
    memset(tag, 0, sizeof tag);
    wr(tag, TAG_MAGIC, 4);
    wr(tag + 4, g->session, 4);
    wr(tag + 8, g->k0 + g->nsec, 4);
    wr(tag + 12, g->start, 4);
    tag[16] = g->proto;
    tag[17] = g->fmt;
    wr(tag + 28, crc32(0, tag, 28), 4);
    if (!df_program(sector_addr(idx), tag, sizeof tag)) {
        finish(DLOG_END_FAILED);
        return false;
    }
    g->nsec++;
    L.fill = 0;
    L.ready = -1;
    L.head = (uint16_t)((idx + 1U) % N);
    if (g->nsec < DLOG_SECTORS_MAX) prep_begin(L.head);  // last: it may drop older logs, which moves the table under G
    return true;
}

// Programs the queue's whole records that fit the running log's sector (at most one chunk); false: nothing could be done now
static bool flush_step(void) {
    if (!L.s_n) return false;
    struct log *g = &L.g[L.n - 1U];
    if (!g->nsec) return open_sector();  // no sector yet
    uint8_t buf[CHUNK];
    unsigned n = 0;
    while (L.s_n >= n + 1U) {
        uint8_t len;
        peek(n, &len, 1);
        if (len < 6U || len > DLOG_REC_MAX || n + len > L.s_n) break;  // never: records are queued whole
        if (n + len > CHUNK || L.fill + n + len > DLOG_DATA_LEN) break;
        peek(n, buf + n, len);
        n += len;
    }
    if (n == 0) return open_sector();  // none open yet, or the next record does not fit this sector
    uint16_t idx = (uint16_t)((g->first + g->nsec - 1U) % N);
    if (!df_program(sector_addr(idx) + DLOG_TAG_LEN + L.fill, buf, n)) {
        finish(DLOG_END_FAILED);
        return false;
    }
    L.fill = (uint16_t)(L.fill + n);
    discard(n);
    return true;
}

void dlog_poll(uint32_t now_ms) {
    L.now_ms = now_ms;
    tick();
    if (!L.chip) return;
    if (df_busy()) return;
    if (L.run && !L.starting && L.s_n && (L.s_n >= FLUSH_BYTES || now_ms - L.s_since >= FLUSH_MS)) {
        if (flush_step()) return;
        if (!L.run) return;
    }
    if (!L.prep) return;
    int r = prep_step();
    if (r == 0) return;
    L.prep = false;
    if (r < 0) {
        if (L.run) finish(DLOG_END_FAILED);
        return;
    }
    L.ready = L.prep_sec;
    L.starting = false;
}

void dlog_flush(void) {
    if (!L.chip || !L.run) return;
    for (unsigned guard = 0; guard < 100000U && L.run && L.s_n; guard++) {
        if (df_busy()) {
            uint8_t b;
            df_read(DF_DLOG_BASE, &b, 1);  // waits for the erase
        }
        if (flush_step()) continue;
        if (!L.run || !L.prep) break;
        int r = prep_step();  // the sector it needs is not ready: finish making it blank
        if (r == 0) continue;
        L.prep = false;
        if (r < 0) {
            finish(DLOG_END_FAILED);
            return;
        }
        L.ready = L.prep_sec;
        L.starting = false;
    }
}

bool dlog_start(uint8_t proto, uint8_t fmt, uint32_t now_ms) {
    if (!L.chip) return false;
    if (L.run) dlog_stop();
    tick();
    L.now_ms = now_ms;
    struct log *g = &L.g[L.n++];  // with 8 kept, the oldest goes at this one's first sector
    memset(g, 0, sizeof *g);
    g->session = L.next_session++;
    g->first = L.head;
    g->proto = proto;
    g->fmt = fmt;
    g->start = clock_local_now(now_ms);
    L.run = L.starting = true;
    L.ready = -1;
    L.end = DLOG_END_NONE;
    L.fill = 0;
    L.s_head = L.s_n = 0;
    L.d_n = L.d_lost = L.dropped = 0;
    L.d_sum = L.d_max = 0;
    memset(&L.st, 0, sizeof L.st);
    L.clk_acc = 0;  // the log's time starts now
    if (L.us) L.clk_last = L.us();
    L.sig++;
    prep_begin(L.head);
    return true;
}

void dlog_stop(void) {
    if (!L.run) return;
    tick();
    put_gap();
    uint8_t b[7];
    b[0] = DLOG_END_STOPPED;
    wr(b + 1, L.clk_acc, 6);
    emit(DLOG_END, b, 7);
    dlog_flush();
    if (L.run) finish(DLOG_END_STOPPED);
}

bool dlog_running(void) { return L.run; }
enum dlog_end dlog_last_end(void) { return L.end; }
bool dlog_active(void) { return L.chip && L.prep; }

// --- stored logs --------------------------------------------------------------------------------------------

unsigned dlog_list(struct dlog_view v[DLOG_VIEWS]) {
    unsigned k = 0;
    for (unsigned j = 0; L.chip && j < L.n; j++) {
        const struct log *g = &L.g[j];
        if (!g->nsec) continue;
        v[k++] = (struct dlog_view){g->session, g->start, g->nsec, g->k0, g->proto, g->fmt};
    }
    return k;
}

uint32_t dlog_signature(void) { return L.sig; }

bool dlog_read_sector(uint32_t session, uint32_t k, uint8_t *dst) {
    if (!L.chip) return false;
    for (unsigned j = 0; j < L.n; j++) {
        const struct log *g = &L.g[j];
        if (g->session != session) continue;
        if (k < g->k0 || k - g->k0 >= g->nsec) return false;
        df_read(sector_addr((g->first + (k - g->k0)) % N), dst, DF_SECTOR);
        return true;
    }
    return false;
}

bool dlog_read_bytes(uint32_t session, uint32_t off, uint8_t *dst, uint32_t n) {
    if (!L.chip) return false;
    for (unsigned j = 0; j < L.n; j++) {
        const struct log *g = &L.g[j];
        if (g->session != session) continue;
        if (off + n > (uint32_t)g->nsec * DF_SECTOR) return false;
        while (n) {
            uint32_t in = off % DF_SECTOR, k = off / DF_SECTOR, c = DF_SECTOR - in < n ? DF_SECTOR - in : n;
            df_read(sector_addr((g->first + k) % N) + in, dst, c);
            dst += c;
            off += c;
            n -= c;
        }
        return true;
    }
    return false;
}

// --- reading records ------------------------------------------------------------------------------------------

bool dlog_next(const uint8_t *d, uint32_t *off, struct dlog_rec *r) {
    uint32_t o = *off;
    if (o + 6U > DLOG_DATA_LEN) return false;
    unsigned len = d[o];
    if (len < 6U || len > DLOG_REC_MAX || o + len > DLOG_DATA_LEN) return false;
    if (rd(d + o + len - 2U, 2) != (crc32(0, d + o, len - 2U) & 0xFFFFU)) return false;
    const uint8_t *b = d + o + 3;  // after length, type and flags
    unsigned bn = len - 5U;        // body bytes from there to the check
    memset(r, 0, sizeof *r);
    r->type = d[o + 1];
    r->flags = d[o + 2];
    switch (r->type) {
    case DLOG_FRAME:
        if (bn < 12U) return false;
        r->t = rd(b, 6);
        r->dur = (uint32_t)rd(b + 6, 3);
        r->baud = (uint32_t)rd(b + 9, 3);
        r->data = b + 12;
        r->n = (uint8_t)(bn - 12U);
        break;
    case DLOG_GAP:
        if (bn < 18U) return false;
        r->t = rd(b, 6);
        r->windows = (uint16_t)rd(b + 6, 2);
        r->dead = (uint32_t)rd(b + 8, 4);
        r->dead_max = (uint32_t)rd(b + 12, 4);
        r->lost = (uint16_t)rd(b + 16, 2);
        r->dropped = (uint16_t)rd(b + 18, 2);
        break;
    case DLOG_ITEM:
        if (bn < 15U) return false;
        r->t = rd(b, 6);
        r->dur = (uint32_t)rd(b + 6, 3);
        r->value = (uint32_t)rd(b + 9, 4);
        r->itflags = (uint16_t)rd(b + 13, 2);
        break;
    case DLOG_END:
        if (bn < 6U) return false;
        r->t = rd(b, 6);
        break;
    default: return false;
    }
    *off = o + len;
    return true;
}

// --- start-up -----------------------------------------------------------------------------------------------

// The tag of sector IDX: false if it has none or it is damaged
static bool read_tag(uint16_t idx, struct log *g, uint32_t *k) {
    uint8_t t[DLOG_TAG_LEN];
    df_read(sector_addr(idx), t, sizeof t);
    if (rd(t, 4) != TAG_MAGIC || rd(t + 28, 4) != crc32(0, t, 28)) return false;
    g->session = (uint32_t)rd(t + 4, 4);
    *k = (uint32_t)rd(t + 8, 4);
    g->start = (uint32_t)rd(t + 12, 4);
    g->proto = t[16];
    g->fmt = t[17];
    return g->session != 0 && *k < N * 4U;
}

void dlog_init(void) {
    uint32_t (*us)(void) = L.us;
    memset(&L, 0, sizeof L);
    L.us = us;
    L.next_session = 1;
    L.ready = -1;
    L.chip = df_info()->state == DF_READY;
    if (!L.chip) return;
    struct log c[DLOG_LOGS * 2U];
    unsigned nc = 0;
    uint32_t top_s = 0, top_k = 0;
    for (uint16_t idx = 0; idx < N; idx++) {
        struct log t;
        uint32_t k;
        memset(&t, 0, sizeof t);
        if (!read_tag(idx, &t, &k)) continue;
        if (t.session > top_s || (t.session == top_s && k >= top_k)) {
            top_s = t.session;
            top_k = k;
            L.head = (uint16_t)((idx + 1U) % N);
        }
        unsigned j = 0;
        while (j < nc && c[j].session != t.session) j++;
        if (j == nc) {
            if (nc == sizeof c / sizeof c[0]) {
                unsigned lo = 0;
                for (unsigned m = 1; m < nc; m++) {
                    if (c[m].session < c[lo].session) lo = m;
                }
                if (c[lo].session > t.session) continue;
                j = lo;
            } else {
                nc++;
            }
            c[j] = t;
            c[j].k0 = k;
            c[j].first = idx;
        } else if (k < c[j].k0) {
            c[j].k0 = k;
            c[j].first = idx;
        }
    }
    L.next_session = top_s + 1U;
    for (unsigned a = 1; a < nc; a++) {
        for (unsigned b = a; b > 0 && c[b - 1U].session > c[b].session; b--) {
            struct log t = c[b];
            c[b] = c[b - 1U];
            c[b - 1U] = t;
        }
    }
    for (unsigned j = nc > DLOG_LOGS ? nc - DLOG_LOGS : 0U; j < nc; j++) {
        struct log *g = &c[j];
        uint16_t n = 1;
        while (n < N) {
            struct log t;
            uint32_t k;
            if (!read_tag((uint16_t)((g->first + n) % N), &t, &k) || t.session != g->session || k != g->k0 + n) break;
            n++;
        }
        g->nsec = n;
        L.g[L.n++] = *g;
    }
}
