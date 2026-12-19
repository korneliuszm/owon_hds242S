#include "scpi_chan.h"

#include <string.h>

// A block's bytes go to the command or are dropped; then its line's end: LF (after any CR), or an error
enum { CHAN_BLK_NONE, CHAN_BLK_TAKE, CHAN_BLK_SKIP, CHAN_BLK_END_TAKE, CHAN_BLK_END_SKIP };

static const struct chan_block_cmd *block;

void chan_block_cmd(const struct chan_block_cmd *cmd) { block = cmd; }

static bool digit(uint8_t c) { return c >= '0' && c <= '9'; }
static bool blank(uint8_t c) { return c == ' ' || c == '\t' || c == '\r'; }

void chan_init(struct scpi_chan *c, uint8_t *buf, size_t cap, unsigned mps) {
    c->buf = buf;
    c->cap = cap;
    c->mps = mps;
    chan_reset(c);
}

void chan_reset(struct scpi_chan *c) {
    if ((c->blk == CHAN_BLK_TAKE || c->blk == CHAN_BLK_END_TAKE) && block) block->abort(c);
    c->blk = CHAN_BLK_NONE;
    c->blk_left = 0;
    c->len = 0;
    c->start = 0;
    c->ready = false;
    c->discarding = false;
}

bool chan_rx(struct scpi_chan *c, const uint8_t *pkt, size_t n) {
    size_t len = c->len;
    if (n > c->cap - len) n = c->cap - len;
    memcpy(c->buf + len, pkt, n);
    c->len = len + n;
    // a '#' too: a block may start, and its 3 s wait (chan_idle) counts only once it has
    if (memchr(c->buf + len, '\n', n) || memchr(c->buf + len, '#', n) || c->cap - c->len < c->mps) c->ready = true;
    return !c->ready;
}

// HEADER (N bytes, no '?') names PATTERN: node by node, each in its short or long form
static bool names(const char *pat, const char *h, size_t n) {
    const char *he = h + n;
    if (*pat == ':') pat++;
    if (h < he && *h == ':') h++;
    for (;;) {
        const char *pe = pat, *e = h;
        while (*pe && *pe != ':') pe++;
        while (e < he && *e != ':') e++;
        if (!scpi_mnemonic_match(pat, (size_t)(pe - pat), h, (size_t)(e - h))) return false;
        if (!*pe || e == he) return !*pe && e == he;
        pat = pe + 1;
        h = e + 1;
    }
}

enum { SCAN_MORE, SCAN_LINE, SCAN_BLOCK };

// From the line's start: its LF (SCAN_LINE), or a block's '#' and digit outside quotes (SCAN_BLOCK), at *AT
static int scan(const struct scpi_chan *c, size_t len, size_t *at) {
    uint8_t q = 0;
    for (size_t i = c->start; i < len; i++) {
        uint8_t ch = c->buf[i];
        if (ch == '\n') {
            *at = i;
            return SCAN_LINE;
        }
        if (q) {
            if (ch == q) q = 0;
        } else if (ch == '"' || ch == '\'') {
            q = ch;
        } else if (ch == '#' && !c->discarding && i + 1 < len && digit(c->buf[i + 1])) {
            *at = i;
            return SCAN_BLOCK;
        }
    }
    return SCAN_MORE;
}

// The block whose '#' is at H: the commands before it on its line run first (OpenOSC: "OUTP OFF;:SOUR:ARB:DATA #..."),
// then its bytes go to the block command or are dropped. False while its length is still arriving
static bool block_start(struct scpi_chan *c, size_t len, size_t h, scpi_out_t *out, bool *replied) {
    unsigned d = (unsigned)(c->buf[h + 1] - '0');
    size_t data = h + 2 + d;
    if (d && data > len) return false;
    uint32_t bytes = 0;
    bool ok = d != 0;  // #0, indefinite: its end can't be told from its data
    for (size_t i = h + 2; ok && i < data; i++) {
        ok = digit(c->buf[i]);
        bytes = bytes * 10U + (uint32_t)(c->buf[i] - '0');  // nine digits at most: no overflow
    }
    if (!ok) {
        scpi_error_push(CHAN_ERR_BLOCK);
        c->discarding = true;  // the rest of the line goes
        c->start = h + 1;
        return true;
    }
    size_t seg = c->start;
    uint8_t q = 0;
    for (size_t i = c->start; i < h; i++) {
        uint8_t ch = c->buf[i];
        if (q) {
            if (ch == q) q = 0;
        } else if (ch == '"' || ch == '\'') {
            q = ch;
        } else if (ch == ';') {
            seg = i + 1;
        }
    }
    if (seg > c->start) *replied = scpi_execute((char *)c->buf + c->start, seg - 1 - c->start, out);
    size_t a = seg, b, e;
    while (a < h && blank(c->buf[a])) a++;
    for (b = a; b < h && !blank(c->buf[b]);) b++;
    for (e = b; e < h && blank(c->buf[e]);) e++;
    bool query = b > a && c->buf[b - 1] == '?';
    size_t hlen = b - a - (query ? 1U : 0U);
    int err = !block || !names(block->pattern, (const char *)c->buf + a, hlen) ? CHAN_ERR_BLOCK_NOT_ALLOWED
              : query                                                                ? SCPI_ERR_PARAM_NOT_ALLOWED
              : e < h                                                                ? SCPI_ERR_DATA_TYPE
                                                                                     : block->begin(c, bytes);
    scpi_error_push(err);
    c->blk = err ? CHAN_BLK_SKIP : CHAN_BLK_TAKE;
    c->blk_failed = err != 0;
    c->blk_left = bytes;
    c->start = data;
    return true;
}

bool chan_step(struct scpi_chan *c, scpi_out_t *out, bool *rearm) {
    size_t len = c->len;
    *rearm = false;
    c->idle_len = (size_t)-1;  // bytes came: chan_idle starts its count again
    for (;;) {
        if (c->blk == CHAN_BLK_TAKE || c->blk == CHAN_BLK_SKIP) {
            size_t n = len - c->start;
            if (n > c->blk_left) n = c->blk_left;
            if (n && c->blk == CHAN_BLK_TAKE) block->data(c, c->buf + c->start, n);
            c->start += n;
            c->blk_left -= (uint32_t)n;
            if (c->blk_left) break;
            c->blk = c->blk == CHAN_BLK_TAKE ? CHAN_BLK_END_TAKE : CHAN_BLK_END_SKIP;
        }
        if (c->blk != CHAN_BLK_NONE) {
            while (c->start < len && c->buf[c->start] == '\r') c->start++;
            if (c->start == len) break;
            bool lf = c->buf[c->start] == '\n', take = c->blk == CHAN_BLK_END_TAKE;
            c->blk = CHAN_BLK_NONE;
            if (lf) {
                c->start++;
            } else {
                c->discarding = true;  // a byte between the block and the LF: the rest of the line goes
                if (!c->blk_failed) scpi_error_push(CHAN_ERR_BLOCK);
            }
            if (take && lf) scpi_error_push(block->end(c));
            else if (take) block->abort(c);
            continue;
        }
        size_t at = 0;
        int k = scan(c, len, &at);
        if (k == SCAN_MORE) break;
        if (k == SCAN_BLOCK) {
            bool replied = false;
            if (!block_start(c, len, at, out, &replied)) break;
            if (replied) return true;
            continue;
        }
        bool drop = c->discarding;
        c->discarding = false;
        bool reply = !drop && scpi_execute((char *)c->buf + c->start, at - c->start, out);
        c->start = at + 1;
        if (reply) return true;
    }
    memmove(c->buf, c->buf + c->start, len - c->start);
    len -= c->start;
    c->start = 0;
    if (len > SCPI_LINE_MAX) {
        scpi_error_push(SCPI_ERR_INPUT_OVERRUN);
        len = 0;
        c->discarding = true;
    }
    c->len = len;
    *rearm = true;
    return false;
}

bool chan_idle(struct scpi_chan *c, uint32_t now) {
    size_t len = c->len;
    if (c->blk == CHAN_BLK_NONE || c->ready || len != c->idle_len) {
        c->idle_len = len;
        c->idle_at = now;
        return false;
    }
    if (now - c->idle_at < CHAN_BLOCK_IDLE_MS) return false;
    scpi_error_push(CHAN_ERR_BLOCK);  // as OpenOSC: a block cut short by 3 s without input
    if (c->blk == CHAN_BLK_TAKE || c->blk == CHAN_BLK_END_TAKE) block->abort(c);
    c->blk = CHAN_BLK_NONE;
    c->len = 0;
    c->start = 0;
    c->discarding = false;
    return true;
}

int chans_poll(struct scpi_chan *const *c, unsigned n, unsigned *rr, scpi_out_t *out, void (*rearm)(struct scpi_chan *)) {
    for (unsigned k = 0; k < n; k++) {
        unsigned i = (*rr + k) % n;
        if (!c[i]->ready) continue;
        bool re;
        if (chan_step(c[i], out, &re)) {
            *rr = i + 1U;
            return (int)i;
        }
        if (re) rearm(c[i]);
    }
    return -1;
}
