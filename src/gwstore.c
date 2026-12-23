#include "gwstore.h"

#include <string.h>

#include "crc32.h"
#include "dataflash.h"
#include "fpgaflash.h"
#include "stockfat.h"

_Static_assert(DF_GW_IMAGE_MAX == FF_SLOT && DF_GW_END <= DF_MLOG_BASE, "the longest image fits, below the logs");

#define PIECE 256U
#define PIECES 4U  // of them summed in one poll: 0.3 ms of SPI

#define MARK_MAGIC 0x4D47534FU  // "OSGM"
#define MARK_LEN 16U            // magic, which, value, CRC-32 of those

enum phase { P_STOCK, P_BLANK, P_ERASE, P_ERASING, P_SUM };

static struct {
    struct gws_status st;
    struct gws_info info;
    enum phase phase;
    uint32_t at, sum;  // the sector (P_BLANK, P_ERASE), or the offset summed
    bool heard;     // a gws_put since the last poll
    uint32_t last;  // when
} S;

static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t rd32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void finish(const char *why) {
    S.st.state = why ? GWS_FAILED : GWS_DONE;
    S.st.why = why;
}

void gws_status(struct gws_status *st) { *st = S.st; }
bool gws_active(void) { return S.st.state == GWS_BUSY || S.st.state == GWS_RECEIVING; }

bool gws_info(struct gws_info *i) {
    uint8_t b[GWS_HEAD];
    if (df_info()->state != DF_READY || gws_active()) return false;
    df_read(DF_GW_BASE, b, sizeof b);
    if (rd32(b) != GWS_MAGIC || rd32(b + 4) != GWS_FORMAT || rd32(b + 60) != crc32(0, b, 60)) return false;
    *i = (struct gws_info){rd32(b + 8), rd32(b + 12), rd32(b + 16), rd32(b + 20)};
    return i->len >= FF_START_LEN && i->len <= DF_GW_IMAGE_MAX;
}

bool gws_read(uint32_t off, void *buf, size_t n) {
    if (df_info()->state != DF_READY || off > DF_GW_IMAGE_MAX || n > DF_GW_IMAGE_MAX - off) return false;
    df_read(DF_GW_IMAGE + off, buf, n);
    return true;
}

static bool blank_sector(uint32_t addr) {
    uint8_t b[PIECE];
    for (uint32_t i = 0; i < DF_SECTOR; i += PIECE) {
        df_read(addr + i, b, PIECE);
        for (unsigned k = 0; k < PIECE; k++) {
            if (b[k] != 0xFFU) return false;
        }
    }
    return true;
}

static uint32_t mark_bytes(enum gws_mark m, uint32_t value, uint8_t b[MARK_LEN]) {
    wr32(b, MARK_MAGIC);
    wr32(b + 4, (uint32_t)m);
    wr32(b + 8, value);
    wr32(b + 12, crc32(0, b, 12));
    return DF_GW_MARKS + (uint32_t)m * DF_SECTOR;
}

bool gws_marked(enum gws_mark m, uint32_t value) {
    uint8_t want[MARK_LEN], b[MARK_LEN];
    uint32_t addr = mark_bytes(m, value, want);
    if (df_info()->state != DF_READY) return false;
    df_read(addr, b, sizeof b);
    return memcmp(b, want, sizeof b) == 0;
}

bool gws_mark(enum gws_mark m, uint32_t value) {
    uint8_t b[MARK_LEN];
    if (gws_marked(m, value)) return true;
    uint32_t addr = mark_bytes(m, value, b);
    return df_info()->state == DF_READY && (blank_sector(addr) || df_erase(addr)) && df_program(addr, b, sizeof b);
}

static uint32_t note_addr(unsigned n) { return DF_GW_MARKS + GWS_IMAGE * DF_SECTOR + MARK_LEN + n; }

bool gws_noted(uint32_t crc, enum gws_note n) {
    uint8_t b;
    if (!gws_marked(GWS_IMAGE, crc)) return false;
    df_read(note_addr((unsigned)n), &b, 1);
    return b != 0xFFU;  // a torn one counts
}

bool gws_note(uint32_t crc, enum gws_note n) {
    static const uint8_t set;
    return gws_mark(GWS_IMAGE, crc) && df_program(note_addr((unsigned)n), &set, 1);
}

unsigned gws_tries(uint32_t crc) {
    unsigned n = 0;
    while (n < GWS_TRIES && gws_noted(crc, (enum gws_note)n)) n++;
    return n;
}

bool gws_try(uint32_t crc) {
    unsigned n = gws_tries(crc);
    return n < GWS_TRIES && gws_note(crc, (enum gws_note)n);
}

// --- the lasting choice ---

#define CHOICE_LEN 32U  // a mark, then a byte that isn't FF once the choice has ended
#define CHOICES (DF_SECTOR / CHOICE_LEN)
#define CHOICE_AT(n) (DF_GW_MARKS + GWS_CHOICE * DF_SECTOR + (uint32_t)(n) * CHOICE_LEN)

// The last entry that isn't blank, -1 if there is none
static int last_choice(uint8_t b[CHOICE_LEN]) {
    for (int n = (int)CHOICES - 1; n >= 0; n--) {
        df_read(CHOICE_AT(n), b, CHOICE_LEN);
        for (unsigned k = 0; k < CHOICE_LEN; k++) {
            if (b[k] != 0xFFU) return n;
        }
    }
    return -1;
}

static enum gws_choice judge(int *n, uint32_t *crc) {
    uint8_t b[CHOICE_LEN], want[MARK_LEN];
    *n = -1;
    *crc = 0;
    if (df_info()->state != DF_READY) return GWS_UNREADABLE;
    *n = last_choice(b);
    if (*n < 0) return GWS_AUTO;
    (void)mark_bytes(GWS_CHOICE, rd32(b + 8), want);
    if (memcmp(b, want, MARK_LEN) != 0) return GWS_UNREADABLE;
    *crc = rd32(b + 8);
    return b[MARK_LEN] == 0xFFU ? GWS_HOLD : GWS_AUTO;
}

enum gws_choice gws_choice(uint32_t *crc) {
    int n;
    return judge(&n, crc);
}

// May the sector be written? An image is stored, so stock's FAT allowed it; or it allows it now; or it was blank
static bool choice_is_ours(void) {
    struct gws_info i;
    return gws_info(&i) || gws_marked(GWS_AREA, 0) || stockfat_range(CHOICE_AT(0), CHOICE_AT(CHOICES)) == SF_FREE;
}

bool gws_choose(bool hold, uint32_t crc) {
    static const uint8_t ended;
    uint8_t b[MARK_LEN];
    uint32_t was;
    int n;
    enum gws_choice c = judge(&n, &was);
    if (c == (hold ? GWS_HOLD : GWS_AUTO) || (hold && c == GWS_UNREADABLE)) return true;
    if (df_info()->state != DF_READY) return false;
    if (!choice_is_ours()) return hold;  // no image can be stored there either: nothing to hold back
    if (!hold) return c == GWS_HOLD ? df_program(CHOICE_AT(n) + MARK_LEN, &ended, 1) : df_erase(CHOICE_AT(0));
    if (++n == (int)CHOICES) {  // full, and the last one has ended: a cut here loses nothing
        if (!df_erase(CHOICE_AT(0))) return false;
        n = 0;
    }
    (void)mark_bytes(GWS_CHOICE, crc, b);
    return df_program(CHOICE_AT(n), b, sizeof b);
}

void gws_forget(void) {
    if (!gws_active()) (void)df_erase(DF_GW_BASE);
}

bool gws_begin(const struct gws_info *i) {
    if (df_info()->state != DF_READY || i->len < FF_START_LEN || i->len > DF_GW_IMAGE_MAX) return false;
    memset(&S, 0, sizeof S);
    S.info = *i;
    S.st.state = GWS_BUSY;
    S.phase = P_STOCK;
    S.st.total = 2U * DF_SECTOR + i->len;
    return true;
}

bool gws_put(uint32_t off, const uint8_t *d, size_t n) {
    S.heard = true;
    if (S.st.state != GWS_RECEIVING || off != S.st.next || n == 0 || n > GWS_PUT_MAX || n > S.info.len - off) return false;
    if (!df_program(DF_GW_IMAGE + off, d, n)) {  // read back and compared
        finish("program failed");
        return false;
    }
    S.st.next += (uint32_t)n;
    S.st.done = S.st.next;
    return true;
}

bool gws_end(void) {
    if (S.st.state != GWS_RECEIVING || S.st.next != S.info.len) return false;
    S.st.state = GWS_BUSY;
    S.st.done = 0;
    S.phase = P_SUM;
    S.at = S.sum = 0;
    return true;
}

// Before anything is erased: no file of stock's may lie from here up to the logs. Without a readable volume nothing says
// what old bytes are, so the area must be blank, or marked as ours since it was
static void stock_step(void) {
    enum stockfat f = stockfat_range(DF_GW_BASE, DF_MLOG_BASE);
    if (f == SF_USED) return finish("stock's files lie where the image goes");
    S.phase = f == SF_FREE || gws_marked(GWS_AREA, 0) ? P_ERASE : P_BLANK;
}

// The area's own mark, cut short: nothing but some of its bits
static bool torn_mark(uint32_t addr) {
    uint8_t want[MARK_LEN], b[PIECE];
    if (mark_bytes(GWS_AREA, 0, want) != addr) return false;
    for (uint32_t i = 0; i < DF_SECTOR; i += PIECE) {
        df_read(addr + i, b, PIECE);
        for (uint32_t k = 0; k < PIECE; k++) {
            if ((uint8_t)~b[k] & (i + k < MARK_LEN ? want[i + k] : 0xFFU)) return false;
        }
    }
    return true;
}

static void blank_step(void) {
    uint32_t addr = DF_GW_BASE + S.at * DF_SECTOR;
    if (addr < DF_MLOG_BASE) {
        if (!blank_sector(addr) && !torn_mark(addr)) return finish("no FAT volume of stock's found, and the image's place isn't empty");
        S.at++;
        return;
    }
    if (!gws_mark(GWS_AREA, 0)) return finish("program failed");
    S.at = 0;
    S.phase = P_ERASE;
}

// The header's sector first, the notes' next, then the image's, as many as it needs; one that is blank already is left alone
static void erase_step(void) {
    uint32_t addr = S.at == 0 ? DF_GW_BASE : S.at == 1 ? DF_GW_MARKS + GWS_IMAGE * DF_SECTOR : DF_GW_BASE + (S.at - 1U) * DF_SECTOR;
    if (S.phase == P_ERASING && df_busy()) return;
    if (!blank_sector(addr)) {
        if (S.phase == P_ERASING) return finish("erase failed");
        if (!df_erase_start(addr)) return finish("erase refused");
        S.phase = P_ERASING;
        return;
    }
    S.phase = P_ERASE;
    S.at++;
    S.st.done = (S.at * DF_SECTOR < S.st.total) ? S.at * DF_SECTOR : S.st.total;
    if (S.st.done < S.st.total) return;
    S.st.state = GWS_RECEIVING;
    S.heard = true;
    S.st.done = S.st.next = 0;
    S.st.total = S.info.len;
}

static void sum_step(void) {
    uint8_t b[FF_START_LEN];
    for (unsigned i = 0; i < PIECES && S.at < S.info.len; i++) {
        uint32_t n = S.info.len - S.at < PIECE ? S.info.len - S.at : PIECE;
        (void)gws_read(S.at, b, n);
        S.sum = crc32(S.sum, b, n);
        S.at += n;
        S.st.done = S.at;
    }
    if (S.at < S.info.len) return;
    if (S.sum != S.info.crc) return finish("wrong CRC");
    (void)gws_read(0, b, sizeof b);
    if (!ff_start_ok(b, sizeof b)) return finish("not an image for this FPGA");
    uint8_t h[GWS_HEAD] = {0};
    const uint32_t w[] = {GWS_MAGIC, GWS_FORMAT, S.info.len, S.info.crc, S.info.build, S.info.version};
    for (unsigned i = 0; i < sizeof w / sizeof w[0]; i++) wr32(h + 4U * i, w[i]);
    wr32(h + 60, crc32(0, h, 60));
    finish(df_program(DF_GW_BASE, h, sizeof h) ? NULL : "program failed");
}

void gws_poll(uint32_t now) {
    if (S.st.state == GWS_RECEIVING) {
        if (S.heard) S.last = now;
        S.heard = false;
        if (now - S.last >= GWS_QUIET_MS) finish("no data for 60 s");
        return;
    }
    if (S.st.state != GWS_BUSY) return;
    switch (S.phase) {
    case P_STOCK: stock_step(); return;
    case P_BLANK: blank_step(); return;
    case P_SUM: sum_step(); return;
    default: erase_step(); return;
    }
}
