#include "shots.h"

#include <string.h>

#include "clock.h"
#include "crc32.h"
#include "dataflash.h"
#include "hot.h"
#include "scrpng.h"

#define SLOTS DF_SHOT_SLOTS
#define FILE_AT DF_PAGE  // the PNG starts on the page after the header's
#define HDR_MAGIC 0x4853534FU  // "OSSH"
#define HDR_VERSION 1U
#define HDR_CRC_AT 76U
#define PNG_ROOM (DF_SHOT_SLOT_BYTES - FILE_AT)  // the file's room in a slot

#define WRITE_STEP (2U * DF_PAGE)   // bytes programmed a main-loop pass: about 1.5 ms
#define BLANK_STEP 2048U            // bytes checked blank a pass: about 0.3 ms at 30 MHz
#define STREAM_IDLE_MS 60000U       // a reader that went away does not hold the slots for ever

_Static_assert(PNG_FILE_MAX <= PNG_ROOM, "the worst-case PNG (stored rows, png_enc.h) fits a slot");
_Static_assert(WRITE_STEP % DF_PAGE == 0, "whole pages");
_Static_assert(DF_SHOT_END <= DF_RAW_BASE + DF_RAW_SIZE, "the slots stay inside our region");

enum phase { PH_IDLE, PH_PREP, PH_CAP, PH_HEAD, PH_CLEAR };
enum msg { M_NONE, M_SAVED, M_FAILED, M_BUSY, M_NOCHIP, M_CANCELLED };

static struct {
    const struct scrpng_hw *hw;
    uint8_t *buf;
    const uint16_t *pal;
    uint16_t (*cd)(void);  // palette entry CD now (the grid; Display > Grid)
    bool chip;
    uint32_t seq[SLOTS];  // 0: no valid shot in the slot
    enum phase ph;
    bool want;   // a save was requested and has not finished: the screen is held
    bool ready;  // slot TARGET is known blank
    bool stream;
    uint8_t target, sec, sslot;  // sslot: the slot a reader streams
    uint16_t at;  // bytes of the sector checked blank
    bool erasing, tried;
    const uint8_t *piece;  // the piece being programmed, and how far
    uint32_t piece_n, piece_done, woff, crc, slen;  // woff: PNG bytes programmed so far; slen: the reader's shot
    bool last_piece;
    uint32_t req_seq, req_ms, req_when, t_req, t_prep, stream_t, now;
    char req_name[SHOT_NAME_LEN + 1];
    enum msg msg;
    uint8_t last;  // 0 none, 1 saved, 2 failed
    uint32_t hold_ms, prep_ms, max_poll_us, saves, fails, png_bytes, inexact;
} S;

static uint32_t slot_base(unsigned slot) { return DF_SHOT_BASE + slot * DF_SHOT_SLOT_BYTES; }

static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t rd32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void hdr_build(uint8_t *h) {
    memset(h, 0, SHOT_HEADER_LEN);
    wr32(h + 0, HDR_MAGIC);
    wr32(h + 4, HDR_VERSION);
    wr32(h + 8, S.req_seq);
    wr32(h + 12, S.req_ms);
    memcpy(h + 16, S.req_name, SHOT_NAME_LEN);
    wr32(h + 24, S.woff);
    wr32(h + 28, S.crc);
    wr32(h + 32, scrpng_inexact());
    wr32(h + 36, S.req_when);  // local seconds at the key press, 0: no time (zero in shots before it)
    wr32(h + HDR_CRC_AT, crc32(0, h, HDR_CRC_AT));
}

static bool hdr_valid(const uint8_t *h) {
    return rd32(h) == HDR_MAGIC && rd32(h + 4) == HDR_VERSION && rd32(h + 8) != 0 && rd32(h + 24) > 0 &&
           rd32(h + 24) <= PNG_ROOM && rd32(h + HDR_CRC_AT) == crc32(0, h, HDR_CRC_AT);
}

// ---- the ring of slots ----

// The slot after the newest valid one (slot 0 when there is none): where the next shot goes
static unsigned next_slot(void) {
    unsigned newest = SLOTS - 1U;
    uint32_t best = 0;
    for (unsigned i = 0; i < SLOTS; i++) {
        if (S.seq[i] > best) {
            best = S.seq[i];
            newest = i;
        }
    }
    return (newest + 1U) % SLOTS;
}

static uint32_t max_seq(void) {
    uint32_t m = 0;
    for (unsigned i = 0; i < SLOTS; i++) {
        if (S.seq[i] > m) m = S.seq[i];
    }
    return m;
}

// The readable slots, oldest first (the newest SHOT_KEEP of the valid ones)
static unsigned listed(uint8_t *out) {
    unsigned m = 0;
    for (unsigned i = 0; i < SLOTS; i++) {
        if (!S.seq[i]) continue;
        unsigned j = m++;
        while (j > 0 && S.seq[out[j - 1]] > S.seq[i]) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = (uint8_t)i;
    }
    if (m > SHOT_KEEP) {
        memmove(out, out + (m - SHOT_KEEP), SHOT_KEEP);
        m = SHOT_KEEP;
    }
    return m;
}

unsigned shots_count(void) {
    uint8_t l[SLOTS];
    return listed(l);
}

uint32_t shots_signature(void) {
    uint8_t l[SLOTS];
    unsigned m = listed(l);
    uint32_t h = m;
    for (unsigned i = 0; i < m; i++) h = h * 2654435761U + S.seq[l[i]];
    return h;
}

// ---- erase ahead: every sector of a slot blank, the header's first, polled ----

static void prep_begin(unsigned slot, uint32_t now) {
    S.target = (uint8_t)slot;
    S.sec = 0;
    S.at = 0;
    S.erasing = S.tried = false;
    S.seq[slot] = 0;  // from here the slot is no shot
    S.ready = false;
    S.t_prep = now;
}

// One small step: 0 going on, 1 the slot is blank, -1 failed (a sector that stays non-blank after its erase, or refused)
static int prep_step(void) {
    uint32_t base = slot_base(S.target) + S.sec * DF_SECTOR;
    if (S.erasing) {
        S.erasing = false;
        S.at = 0;
    }
    uint8_t b[128];
    uint32_t end = S.at + BLANK_STEP < DF_SECTOR ? S.at + BLANK_STEP : DF_SECTOR;
    while (S.at < end) {
        df_read(base + S.at, b, sizeof b);
        for (unsigned i = 0; i < sizeof b; i++) {
            if (b[i] == 0xFFU) continue;
            if (S.tried || !df_erase_start(base)) return -1;
            S.tried = S.erasing = true;
            return 0;
        }
        S.at = (uint16_t)(S.at + sizeof b);
    }
    S.sec++;
    S.at = 0;
    S.tried = false;
    return S.sec == DF_SHOT_SLOT_SECTORS ? 1 : 0;
}

static void finish_save(enum msg m) {
    S.want = false;
    S.msg = m;
    S.last = m == M_SAVED ? 1 : 2;
    if (m == M_SAVED) S.saves++;
    else S.fails++;
    S.hold_ms = S.now - S.t_req;
}

static void fail_save(void) {
    scrpng_stop();
    S.ready = false;  // the slot may hold a few programmed pages
    S.ph = PH_IDLE;
    finish_save(M_FAILED);
}

static void cap_begin(void) {
    S.ph = PH_CAP;
    S.woff = S.crc = S.piece_n = S.piece_done = 0;
    S.last_piece = false;
    scrpng_start(S.hw, S.buf, S.pal, S.cd(), S.now);
}

static void prep_poll(void) {
    if ((S.stream && S.sslot == S.target) || df_busy()) return;  // its reader goes first; an erase of the settings ring is not waited for
    int r = prep_step();
    if (r == 0) return;
    if (S.ph == PH_CLEAR) {
        if (r > 0 && ++S.target < SLOTS) {
            prep_begin(S.target, S.now);
            return;
        }
        S.ph = PH_IDLE;
        if (r > 0) {  // all blank; the first slot is the next
            prep_begin(next_slot(), S.now);
            S.ph = PH_PREP;
        } else {
            S.fails++;
        }
        return;
    }
    if (r < 0) {
        if (S.want) {
            fail_save();
        } else {
            S.ph = PH_IDLE;
            S.fails++;
        }
        return;
    }
    S.ready = true;
    S.prep_ms = S.now - S.t_prep;
    if (S.want) cap_begin();
    else S.ph = PH_IDLE;
}

// The read-back and the file going into the slot: a piece (one block's 6 rows) is read and encoded, then programmed
// two pages a pass, then the next
static void cap_poll(void) {
    if (S.piece_done < S.piece_n) {
        if (df_busy()) return;
        uint32_t n = S.piece_n - S.piece_done < WRITE_STEP ? S.piece_n - S.piece_done : WRITE_STEP;
        if (!df_program(slot_base(S.target) + FILE_AT + S.woff + S.piece_done, S.piece + S.piece_done, n)) return fail_save();
        S.piece_done += n;
        if (S.piece_done == S.piece_n) {
            S.woff += S.piece_n;
            S.piece_n = S.piece_done = 0;
            if (S.last_piece) S.ph = PH_HEAD;
        }
        return;
    }
    uint8_t *p;
    size_t n;
    enum scrpng_r r = scrpng_step(S.now, 0, &p, &n);
    if (r == SCRPNG_WAIT) return;
    if (r != SCRPNG_PIECE && r != SCRPNG_LAST) return fail_save();
    if (S.woff + n > PNG_ROOM || (r == SCRPNG_LAST && scrpng_timeouts())) return fail_save();  // a block the FPGA did not answer is no shot
    S.crc = crc32(S.crc, p, n);
    S.piece = p;
    S.piece_n = (uint32_t)n;
    S.piece_done = 0;
    S.last_piece = r == SCRPNG_LAST;
}

static void head_poll(void) {
    if (df_busy()) return;
    uint8_t h[SHOT_HEADER_LEN];
    hdr_build(h);
    if (!df_program(slot_base(S.target), h, sizeof h)) return fail_save();
    S.seq[S.target] = S.req_seq;
    S.png_bytes = S.woff;
    S.inexact = scrpng_inexact();
    S.ready = false;
    S.ph = PH_IDLE;
    finish_save(M_SAVED);
    prep_begin(next_slot(), S.now);  // the one to be recycled, while the screen is free
    S.ph = PH_PREP;
}

void shots_poll(uint32_t now_ms) {
    if (!S.chip) return;
    uint32_t t0 = df_now_us();
    S.now = now_ms;
    if (S.stream && now_ms - S.stream_t > STREAM_IDLE_MS) S.stream = false;
    switch (S.ph) {
    case PH_PREP:
    case PH_CLEAR: prep_poll(); break;
    case PH_CAP: cap_poll(); break;
    case PH_HEAD: head_poll(); break;
    default: break;
    }
    uint32_t us = df_now_us() - t0;
    if (us > S.max_poll_us) S.max_poll_us = us;
}

SLOW void shots_init(const struct scrpng_hw *hw, uint8_t *buf, const uint16_t *pal13, uint16_t (*pal_cd)(void)) {
    memset(&S, 0, sizeof S);
    S.hw = hw;
    S.buf = buf;
    S.pal = pal13;
    S.cd = pal_cd;
    S.chip = df_info()->state == DF_READY;
    if (!S.chip) return;
    for (unsigned i = 0; i < SLOTS; i++) {
        uint8_t h[SHOT_HEADER_LEN];
        df_read(slot_base(i), h, sizeof h);
        if (hdr_valid(h)) S.seq[i] = rd32(h + 8);
    }
    prep_begin(next_slot(), 0);
    S.ph = PH_PREP;
}

SLOW bool shots_request(const char *screen, uint32_t now_ms) {
    if (!S.chip) {
        S.msg = M_NOCHIP;
        return false;
    }
    // Not while one is going, a Clear runs, or its slot is still being read (a save waits for no reader)
    if (S.want || S.ph == PH_CLEAR || (S.stream && S.sslot == next_slot()) || S.ph == PH_CAP || S.ph == PH_HEAD) {
        S.msg = M_BUSY;
        return false;
    }
    S.req_seq = max_seq() + 1U;
    S.req_ms = now_ms;
    S.req_when = clock_local_now(now_ms);
    S.t_req = S.now = now_ms;
    memset(S.req_name, 0, sizeof S.req_name);
    for (unsigned i = 0; i < SHOT_NAME_LEN && screen[i]; i++) S.req_name[i] = screen[i];
    S.want = true;
    if (S.ph == PH_IDLE) {
        if (S.ready && S.target == next_slot()) {
            cap_begin();
        } else {
            prep_begin(next_slot(), now_ms);
            S.ph = PH_PREP;
        }
    }
    return true;
}

bool shots_busy(void) { return S.want; }

void shots_request_id(uint32_t *seq, uint32_t *ms) {
    *seq = S.req_seq;
    *ms = S.req_ms;
}

bool shots_has(uint32_t seq) {
    uint8_t l[SLOTS];
    unsigned m = listed(l);
    for (unsigned i = 0; i < m; i++) {
        if (S.seq[l[i]] == seq) return true;
    }
    return false;
}
bool shots_active(void) { return S.chip && S.ph != PH_IDLE; }

void shots_abort(void) {
    if (!S.want) return;
    scrpng_stop();
    S.want = false;
    S.ready = false;
    S.ph = PH_IDLE;
    S.msg = M_CANCELLED;
}

bool shots_take_message(char *buf, size_t cap) {
    if (S.msg == M_NONE || cap < 24) return false;
    static const char *const text[] = {"", "", "Save failed", "Busy, try again", "No data flash", "Save canceled"};
    const char *t = text[S.msg];
    size_t n = 0;
    if (S.msg == M_SAVED) {
        unsigned c = shots_count();
        memcpy(buf, "Saved ", 6);
        n = 6;
        if (c >= 10) buf[n++] = (char)('0' + c / 10U);
        buf[n++] = (char)('0' + c % 10U);
        memcpy(buf + n, "/20", 3);
        n += 3;
    } else {
        while (t[n]) {
            buf[n] = t[n];
            n++;
        }
    }
    buf[n] = 0;
    S.msg = M_NONE;
    return true;
}

// ---- reading ----

bool shots_info(unsigned n, struct shot_info *i) {
    uint8_t l[SLOTS], h[SHOT_HEADER_LEN];
    if (n < 1 || n > listed(l)) return false;
    df_read(slot_base(l[n - 1]), h, sizeof h);
    if (!hdr_valid(h)) return false;
    i->seq = rd32(h + 8);
    i->ms = rd32(h + 12);
    memcpy(i->screen, h + 16, SHOT_NAME_LEN);
    i->screen[SHOT_NAME_LEN] = 0;
    i->bytes = rd32(h + 24);
    i->when = rd32(h + 36);
    return true;
}

// The file of a slot: its length from the header, the bytes read and their CRC-32 checked against it
static bool file_of(unsigned slot, uint32_t *len) {
    uint8_t h[SHOT_HEADER_LEN], b[128];
    df_read(slot_base(slot), h, sizeof h);
    if (!hdr_valid(h)) return false;
    *len = rd32(h + 24);
    uint32_t c = 0;
    for (uint32_t o = 0; o < *len; o += sizeof b) {
        uint32_t k = *len - o < sizeof b ? *len - o : (uint32_t)sizeof b;
        df_read(slot_base(slot) + FILE_AT + o, b, k);
        c = crc32(c, b, k);
    }
    return c == rd32(h + 28);
}

bool shots_verify(unsigned n) {
    uint8_t l[SLOTS];
    uint32_t len;
    return n >= 1 && n <= listed(l) && file_of(l[n - 1], &len);
}

bool shots_stream_begin(unsigned n) {
    uint8_t l[SLOTS];
    if (!S.chip || n < 1 || n > listed(l) || !file_of(l[n - 1], &S.slen)) return false;
    S.sslot = l[n - 1];  // by slot: a save meanwhile renumbers the list
    S.stream = true;
    S.stream_t = S.now;
    return true;
}

uint32_t shots_stream_len(void) { return S.stream ? S.slen : 0; }

bool shots_read(uint32_t off, void *buf, size_t len) {
    if (!S.stream || off > S.slen || len > S.slen - off) return false;
    S.stream_t = S.now;
    df_read(slot_base(S.sslot) + FILE_AT + off, buf, len);
    return true;
}

void shots_stream_end(void) { S.stream = false; }

SLOW bool shots_clear(void) {
    if (!S.chip || S.want || S.stream || S.ph == PH_CLEAR) return false;
    memset(S.seq, 0, sizeof S.seq);
    prep_begin(0, S.now);
    S.ph = PH_CLEAR;
    return true;
}

// ---- status text ----

static void put(char **p, char *end, const char *s) {
    while (*s && *p < end) *(*p)++ = *s++;
}
static void putu(char **p, char *end, uint32_t v) {
    char t[11];
    unsigned n = 0;
    do {
        t[n++] = (char)('0' + v % 10U);
        v /= 10U;
    } while (v);
    while (n) {
        if (*p < end) *(*p)++ = t[--n];
        else n--;
    }
}

SLOW size_t shots_status(char *buf, size_t cap) {
    if (cap < SHOTS_STATUS_MIN) return 0;
    static const char *const ph[] = {"idle", "erasing", "saving", "saving", "clearing"};
    char *p = buf, *end = buf + cap - 1;
    put(&p, end, "state=");
    put(&p, end, !S.chip ? "nochip" : ph[S.ph]);
    put(&p, end, ",count=");
    putu(&p, end, S.chip ? shots_count() : 0);
    put(&p, end, ",keep=20,slots=21,next=");
    putu(&p, end, next_slot());
    put(&p, end, ",ready=");
    put(&p, end, S.ready ? "1" : "0");
    put(&p, end, ",seq=");
    putu(&p, end, max_seq());
    put(&p, end, ",last=");
    put(&p, end, S.last == 1 ? "ok" : S.last == 2 ? "failed" : "none");
    put(&p, end, ",hold_ms=");
    putu(&p, end, S.hold_ms);
    put(&p, end, ",prep_ms=");
    putu(&p, end, S.prep_ms);
    put(&p, end, ",png_bytes=");
    putu(&p, end, S.png_bytes);
    put(&p, end, ",inexact=");
    putu(&p, end, S.inexact);
    put(&p, end, ",max_poll_us=");
    putu(&p, end, S.max_poll_us);
    put(&p, end, ",saves=");
    putu(&p, end, S.saves);
    put(&p, end, ",fails=");
    putu(&p, end, S.fails);
    *p = 0;
    return (size_t)(p - buf);
}
