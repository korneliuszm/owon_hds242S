#include "dflash_report.h"

#include <string.h>

#include "crc32.h"
#include "dataflash.h"

struct rep {
    char *p;
    size_t n, cap;
};

static void str(struct rep *r, const char *s) {
    while (*s && r->n + 1 < r->cap) r->p[r->n++] = *s++;
}

// Unsigned number in BASE, at least MIN digits
static void num(struct rep *r, uint32_t v, uint32_t base, unsigned min) {
    char t[12];
    unsigned n = 0;
    do {
        t[n++] = "0123456789ABCDEF"[v % base];
        v /= base;
    } while (v || n < min);
    char s[13];
    for (unsigned i = 0; i < n; i++) s[i] = t[n - 1 - i];
    s[n] = 0;
    str(r, s);
}

// "v<version>:<length>:<CRC-32 of the payload>" of the newest valid record, or "none": read into BUF before any text
struct rec_sum {
    bool any;
    uint16_t ver, len;
    uint32_t crc;
};

static struct rec_sum record_sum(const struct slog_flash *f, uint8_t *buf) {
    struct rec_sum q = {false, 0, 0, 0};
    if (!slog_read_newest(f, &q.ver, buf, SLOG_MAX, &q.len)) return q;
    q.any = true;
    q.crc = crc32(0, buf, q.len < SLOG_MAX ? q.len : SLOG_MAX);
    return q;
}

static void record(struct rep *r, const struct rec_sum *q) {
    if (!q->any) {
        str(r, "none");
        return;
    }
    str(r, "v");
    num(r, q->ver, 10, 1);
    str(r, ":");
    num(r, q->len, 10, 1);
    str(r, ":");
    num(r, q->crc, 16, 8);
}

static void pair(struct rep *r, uint32_t a, uint32_t b) {
    num(r, a, 10, 1);
    str(r, "/");
    num(r, b, 10, 1);
}

size_t dflash_report(char *buf, size_t cap, const char *store, uint32_t sck_hz) {
    if (cap < REPORT_MIN) return 0;
    df_status();  // allowed while an erase runs
    const struct df_info *i = df_info();
    struct rec_sum q = {false, 0, 0, 0};  // the record is read into BUF first (no buffer on the stack), the text after
    if (i->state == DF_READY) q = record_sum(df_ring(), (uint8_t *)buf);
    struct rep r = {buf, 0, cap};
    str(&r, "jedec=");
    for (int k = 0; k < 3; k++) num(&r, i->jedec[k], 16, 2);
    str(&r, ",state=");
    str(&r, df_state_name(i->state));
    str(&r, ",sr=");
    num(&r, i->sr1, 16, 2);
    str(&r, "/");
    num(&r, i->sr2, 16, 2);
    str(&r, ",store=");
    str(&r, store);
    str(&r, ",sck=");
    num(&r, sck_hz, 10, 1);
    str(&r, ",prog_us=");
    pair(&r, i->last_prog_us, i->max_prog_us);
    str(&r, ",erase_us=");
    pair(&r, i->last_erase_us, i->max_erase_us);
    str(&r, ",progs=");
    num(&r, i->progs, 10, 1);
    str(&r, ",erases=");
    num(&r, i->erases, 10, 1);
    str(&r, ",errors=");
    num(&r, i->errors, 10, 1);
    str(&r, ",refused=");
    num(&r, i->refused, 10, 1);
    str(&r, ",ring=");
    record(&r, &q);
    r.p[r.n] = 0;
    return r.n;
}
