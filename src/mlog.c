#include "mlog.h"

#include <string.h>

#include "clock.h"
#include "crc32.h"
#include "dataflash.h"
#include "hot.h"
#include "logcsv.h"

#define N DF_MLOG_SECTORS
#define TAG_MAGIC 0x4C4D534FU  // "OSML" (OSMT: before the start time, unreleased)
#define TAG_LEN 28U  // magic, session, index | interval << 24, the start (local seconds, 0: none), spare, CRC-32 at 24
#define ROW_LEN 12U
#define TENTHS_MAX 0x07FFFFFFU  // 27 bits: 155 days
#define BLANK_STEP 2048U        // bytes checked blank a pass
#define CANDIDATES (2U * MLOG_LOGS)

_Static_assert(TAG_LEN + MLOG_ROWS_PER_SECTOR * ROW_LEN == DF_SECTOR, "a sector holds its tag and rows");
_Static_assert(N < 0x1000000U, "a sector index fits the tag's 24 bits");
_Static_assert(METER_FUNC_COUNT < METER_LOG_CLAMP_DC && METER_LOG_CLAMP_AC < 32, "the function fits 5 bits");

static const uint16_t secs[MLOG_INTERVALS] = {1, 2, 5, 10, 30, 60, 120, 300, 600};
static const char *const inames[MLOG_INTERVALS] = {"1 s", "2 s", "5 s", "10 s", "30 s", "1 min", "2 min", "5 min", "10 min"};

uint32_t mlog_interval_s(unsigned index) { return index < MLOG_INTERVALS ? secs[index] : 1U; }
const char *mlog_interval_name(unsigned index) { return inames[index < MLOG_INTERVALS ? index : 0]; }

// A stored log: its sectors are FIRST (ring index), the next ones in ring order, NSEC in all; K0 is FIRST's index in the
// log (sectors before it gave way); the last sector holds LAST rows, the others are full
struct log {
    uint32_t session, k0, last, start;
    uint16_t first, nsec;
    uint8_t interval;
};

static struct {
    bool chip, run, starting, prep, erasing, tried;
    unsigned n;  // logs; the running one is the last (a 21st until its first row drops the oldest)
    struct log g[MLOG_LOGS + 1U];
    uint32_t next_session, sig, due;
    uint32_t last_ms, tenths, rem_ms;  // the running log's time: summed per poll, so it never wraps with the ms clock
    uint16_t head;      // where the next sector goes: after the newest
    uint16_t prep_sec;  // the sector being made blank
    int32_t ready;      // the one known blank ahead (-1: none)
    uint16_t at;
    enum mlog_end end;
} L;

static uint32_t sector_addr(uint32_t idx) { return DF_MLOG_BASE + idx * DF_SECTOR; }
static uint32_t rows_of(const struct log *g) {
    return g->nsec ? (g->nsec - 1U) * MLOG_ROWS_PER_SECTOR + g->last : 0U;
}

static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static void drop(unsigned j) {
    memmove(&L.g[j], &L.g[j + 1U], (L.n - j - 1U) * sizeof L.g[0]);
    L.n--;
    L.sig++;
}

// Sector IDX is about to be erased: a stored log holding it loses it and every sector before it (a ring writes in
// order, so it is the oldest log's first sector). Losing rows does not change the signature (no new drive list every
// sector); a log that goes does.
static void evict(uint16_t idx) {
    for (unsigned j = 0; j < L.n; j++) {
        struct log *g = &L.g[j];
        if (L.run && j + 1U == L.n) continue;  // the running log never meets its own sectors (MLOG_ROWS_MAX)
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

static void finish(enum mlog_end e) {
    if (L.run && L.g[L.n - 1U].nsec == 0) L.n--;  // never got a row: not kept
    L.run = L.starting = L.prep = false;
    L.end = e;
    L.sig++;
}

SLOW bool mlog_start(unsigned interval, uint32_t now_ms) {
    if (!L.chip) return false;
    if (L.run) finish(MLOG_END_STOPPED);
    struct log *g = &L.g[L.n++];  // with 20 kept, the oldest goes at this one's first row
    memset(g, 0, sizeof *g);
    g->session = L.next_session++;
    g->first = L.head;
    g->interval = (uint8_t)(interval < MLOG_INTERVALS ? interval : 0U);
    g->start = clock_local_now(now_ms);
    L.run = L.starting = true;
    L.ready = -1;
    L.end = MLOG_END_NONE;
    L.last_ms = now_ms;
    L.tenths = L.rem_ms = 0;
    L.sig++;
    prep_begin(L.head);
    return true;
}

void mlog_stop(void) {
    if (L.run) finish(MLOG_END_STOPPED);
}

bool mlog_running(void) { return L.run; }
enum mlog_end mlog_last_end(void) { return L.end; }
bool mlog_active(void) { return L.chip && L.prep; }

// The row's check: over its first 8 bytes and the session, never the blank word
static uint32_t row_check(uint32_t session, const uint8_t *r) {
    uint32_t c = crc32(session, r, 8);
    return c == 0xFFFFFFFFU ? 0xFFFFFFFEU : c;
}

static uint32_t row_addr(uint16_t idx, uint32_t slot) { return sector_addr(idx) + TAG_LEN + slot * ROW_LEN; }

static bool write_row(const struct mlog_sample *s) {
    if (L.tenths > TENTHS_MAX) {
        finish(MLOG_END_FULL);
        return true;
    }
    if (L.n > MLOG_LOGS && L.g[L.n - 1U].nsec == 0) drop(0);  // its first row: the oldest of 20 goes
    struct log *g = &L.g[L.n - 1U];
    uint32_t i = rows_of(g), tenths = L.tenths;
    uint16_t idx = (uint16_t)((g->first + i / MLOG_ROWS_PER_SECTOR) % N);
    bool ahead = false;
    if (i % MLOG_ROWS_PER_SECTOR == 0) {  // a new sector: its tag, then (after the row) the next one erased ahead
        uint8_t tag[TAG_LEN];
        wr32(tag, TAG_MAGIC);
        wr32(tag + 4, g->session);
        wr32(tag + 8, i / MLOG_ROWS_PER_SECTOR | (uint32_t)g->interval << 24);
        wr32(tag + 12, g->start);
        memset(tag + 16, 0, 8);
        wr32(tag + 24, crc32(0, tag, 24));
        if (!df_program(sector_addr(idx), tag, sizeof tag)) return false;
        g->nsec++;
        g->last = 0;
        L.head = (uint16_t)((idx + 1U) % N);
        ahead = g->nsec < N - 1U;
    }
    float v = !s->have ? LOGCSV_NONE : s->ol ? LOGCSV_OL : s->value;
    uint32_t vb;
    memcpy(&vb, &v, 4);
    uint8_t r[ROW_LEN];
    wr32(r, vb);
    wr32(r + 4, tenths | (uint32_t)(s->func < METER_FUNC_COUNT || s->func >= METER_LOG_CLAMP_DC ? s->func : METER_FUNC_COUNT) << 27);
    wr32(r + 8, row_check(g->session, r));
    uint32_t a = row_addr(idx, i % MLOG_ROWS_PER_SECTOR);
    if (!df_program(a, r, 8) || !df_program(a + 8U, r + 8, 4)) return false;  // the check last
    g->last++;
    if (rows_of(g) == MLOG_ROWS_MAX) finish(MLOG_END_FULL);
    else if (ahead) prep_begin(L.head);  // last: it may drop older logs, which moves the table under G
    return true;
}

void mlog_poll(uint32_t now_ms, const struct mlog_sample *s) {
    if (!L.chip) return;
    if (L.run) {  // the time since the start, from the steps of the ms clock
        L.rem_ms += now_ms - L.last_ms;
        L.last_ms = now_ms;
        L.tenths += L.rem_ms / 100U;
        L.rem_ms %= 100U;
    }
    if (df_busy()) return;
    if (L.run && !L.starting && (int32_t)(now_ms - L.due) >= 0) {
        const struct log *g = &L.g[L.n - 1U];
        uint32_t i = rows_of(g);
        if (i % MLOG_ROWS_PER_SECTOR != 0 || L.ready == (int32_t)((g->first + i / MLOG_ROWS_PER_SECTOR) % N)) {
            uint32_t step = mlog_interval_s(g->interval) * 1000U;
            if (!write_row(s)) return finish(MLOG_END_FAILED);
            L.due += step;
            if ((int32_t)(now_ms - L.due) >= 0) L.due = now_ms + step;  // late (a long erase): no burst of rows
            return;
        }
    }
    if (!L.prep) return;
    int r = prep_step();
    if (r == 0) return;
    L.prep = false;
    if (r < 0) {
        if (L.run) finish(MLOG_END_FAILED);
        return;
    }
    L.ready = L.prep_sec;
    if (L.starting) {
        L.starting = false;
        L.due = now_ms;  // the first row now
    }
}

static void view_of(const struct log *g, struct mlog_view *v) {
    v->session = g->session;
    v->first = g->k0 * MLOG_ROWS_PER_SECTOR;
    v->rows = rows_of(g);
    v->interval = g->interval;
    v->start = g->start;
}

unsigned mlog_list(struct mlog_view v[MLOG_LOGS]) {
    unsigned k = 0;
    for (unsigned j = 0; L.chip && j < L.n; j++) {
        if (L.g[j].nsec) view_of(&L.g[j], &v[k++]);
    }
    return k;
}

void mlog_view(struct mlog_view *v) {
    memset(v, 0, sizeof *v);
    if (L.chip && L.n && L.g[L.n - 1U].nsec) view_of(&L.g[L.n - 1U], v);
}

uint32_t mlog_signature(void) { return L.sig; }

// 1 a whole row, 0 never written (its check blank), -1 torn (a power cut while it was written)
static int read_row(uint32_t session, uint16_t idx, uint32_t slot, uint32_t *tw, float *value) {
    uint8_t r[ROW_LEN];
    df_read(row_addr(idx, slot), r, sizeof r);
    uint32_t vb = rd32(r);
    memcpy(value, &vb, 4);
    *tw = rd32(r + 4);
    if (rd32(r + 8) == 0xFFFFFFFFU) return 0;
    return rd32(r + 8) == row_check(session, r) ? 1 : -1;
}

bool mlog_row(uint32_t session, uint32_t i, uint32_t *tenths, enum meter_func *f, float *value) {
    if (!L.chip) return false;
    for (unsigned j = 0; j < L.n; j++) {
        const struct log *g = &L.g[j];
        if (g->session != session) continue;
        uint32_t base = g->k0 * MLOG_ROWS_PER_SECTOR, tw;
        if (i < base || i - base >= rows_of(g)) return false;
        uint16_t idx = (uint16_t)((g->first + (i - base) / MLOG_ROWS_PER_SECTOR) % N);
        if (read_row(session, idx, i % MLOG_ROWS_PER_SECTOR, &tw, value) != 1) return false;
        *tenths = tw & TENTHS_MAX;
        *f = (enum meter_func)(tw >> 27);
        return true;
    }
    return false;
}

// The tag of sector IDX: false if it has none or it is damaged
static bool read_tag(uint16_t idx, uint32_t *session, uint32_t *k, uint8_t *interval, uint32_t *start) {
    uint8_t t[TAG_LEN];
    df_read(sector_addr(idx), t, sizeof t);
    if (rd32(t) != TAG_MAGIC || rd32(t + 24) != crc32(0, t, 24)) return false;
    *session = rd32(t + 4);
    *start = rd32(t + 12);
    *k = rd32(t + 8) & 0xFFFFFFU;
    *interval = (uint8_t)(rd32(t + 8) >> 24);
    return *session != 0 && *k < N;
}

// The rows of the last sector of a log: written rows are a prefix; a torn last one does not count
static uint32_t last_rows(uint32_t session, uint16_t idx) {
    uint32_t lo = 0, hi = MLOG_ROWS_PER_SECTOR, tw;
    float v;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2U;
        if (read_row(session, idx, mid, &tw, &v) != 0) lo = mid + 1U;
        else hi = mid;
    }
    if (lo > 0 && read_row(session, idx, lo - 1U, &tw, &v) != 1) lo--;
    return lo;
}

SLOW void mlog_init(void) {
    memset(&L, 0, sizeof L);
    L.next_session = 1;
    L.ready = -1;
    L.chip = df_info()->state == DF_READY;
    if (!L.chip) return;
    // Every tag: the newest sessions' first kept sectors, and the newest sector of all (the next goes after it)
    struct log c[CANDIDATES];
    unsigned nc = 0;
    uint32_t top_s = 0, top_k = 0;
    for (uint16_t idx = 0; idx < N; idx++) {
        uint32_t s, k, st;
        uint8_t iv;
        if (!read_tag(idx, &s, &k, &iv, &st)) continue;
        if (s > top_s || (s == top_s && k >= top_k)) {
            top_s = s;
            top_k = k;
            L.head = (uint16_t)((idx + 1U) % N);
        }
        unsigned j = 0;
        while (j < nc && c[j].session != s) j++;
        if (j == nc) {
            if (nc == CANDIDATES) {  // full: replace the oldest, if this one is newer
                unsigned lo = 0;
                for (unsigned m = 1; m < nc; m++) {
                    if (c[m].session < c[lo].session) lo = m;
                }
                if (c[lo].session > s) continue;
                j = lo;
            } else {
                nc++;
            }
            c[j] = (struct log){s, k, 0, st, idx, 0, iv};
        } else if (k < c[j].k0) {
            c[j].k0 = k;
            c[j].first = idx;
        }
    }
    L.next_session = top_s + 1U;
    // Oldest first, the newest MLOG_LOGS kept; each is its chain of sectors from its first kept one
    for (unsigned a = 1; a < nc; a++) {
        for (unsigned b = a; b > 0 && c[b - 1U].session > c[b].session; b--) {
            struct log t = c[b];
            c[b] = c[b - 1U];
            c[b - 1U] = t;
        }
    }
    for (unsigned j = nc > MLOG_LOGS ? nc - MLOG_LOGS : 0U; j < nc; j++) {
        struct log *g = &c[j];
        uint16_t n = 1;
        while (n < N) {
            uint32_t s, k, st;
            uint8_t iv;
            if (!read_tag((uint16_t)((g->first + n) % N), &s, &k, &iv, &st) || s != g->session || k != g->k0 + n) break;
            n++;
        }
        g->nsec = n;
        g->last = last_rows(g->session, (uint16_t)((g->first + n - 1U) % N));
        if (rows_of(g) > 0) L.g[L.n++] = *g;
    }
}
