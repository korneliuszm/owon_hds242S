#include "mbdiag.h"
#include <string.h>

#if defined(__arm__) && defined(BOARD_HDS242S_V12)
__attribute__((section(".mbdiag")))
#endif
struct mb_stats mb;
struct mb_options mb_opt;
const char *const mb_states[] = {"OFF", "RUN", "HOLD", "WAIT", "CONFIG", "STOPPED"};
const uint8_t mb_codes[11] = {1, 2, 3, 4, 5, 6, 15, 16, 17, 23, 0};
static const uint8_t ex_codes[] = {1, 2, 3, 4, 5, 6, 8, 10, 11, 0};
static unsigned index_of(const uint8_t *codes, unsigned code) {
    unsigned i = 0;
    while (codes[i] && codes[i] != code)
        i++;
    return i;
}
const char *mb_exception(unsigned code) {
    static const char *const names[] = {"Illegal Function",
                                        "Illegal Data Address",
                                        "Illegal Data Value",
                                        "Server Device Failure",
                                        "Acknowledge",
                                        "Server Device Busy",
                                        "Memory Parity Error",
                                        "Gateway Path Unavailable",
                                        "Gateway Target No Response",
                                        "Unknown Exception"};
    return names[index_of(ex_codes, code)];
}
static uint32_t clock_us;
static bool counting;
static float us;
static uint64_t record_start, resumed;
static struct {
    uint8_t data[DECODE_MAX];
    unsigned end;
    bool valid;
} pending;

static void inc(unsigned *p) {
    if (*p != UINT32_MAX) ++*p;
}
void mb_reset(void) {
    memset(&mb, 0, sizeof mb);
    pending.valid = counting = false;
    resumed = 0;
    mb_opt.changed = 0;
}
void mb_tick(uint32_t now, bool active) {
    if (counting) mb.active += (uint32_t)(now - clock_us);
    if (!counting && active) resumed = mb.active;
    clock_us = now;
    counting = active;
}
int mb_coverage(void) {
    return mb.active && mb.captures ? (int)(1000 * mb.observed / mb.active) : -1;
}
static void error(struct mb_event e) {
    mb.err[mb.head] = e;
    mb.head = (mb.head + 1) % MB_ERRORS;
    if (mb.errors < MB_ERRORS) mb.errors++;
}
bool mb_begin(const struct decode_tap *c) {
    pending.valid = false;
    if (mb.state != MB_RUN || !c->running || c->proto != DECODE_MODBUS || !(c->rate_hz > 0)) return false;
    // ready_us can precede the latest poll. Use unsigned differences for the 32-bit clock.
    int32_t dt = (int32_t)(c->ready_us - clock_us);
    if (dt > 0) mb_tick(c->ready_us, true);
    uint64_t age = dt < 0 ? (uint32_t)(-(int64_t)dt) : 0;
    if (age >= mb.active) return false;
    uint64_t end = mb.active - age;
    if (end <= mb.last_end) return false;
    us = 1e6f / (float)c->rate_hz;
    uint64_t len = (uint64_t)(us * c->samples + 0.5f);
    record_start = end > len ? end - len : 0;
    if (record_start < mb.last_end || record_start < resumed || end < len)
        return false; // never count overlapping reads twice
    if (record_start > mb.last_end) {
        uint64_t gap = record_start - mb.last_end;
        inc(&mb.gaps);
        if (gap > mb.longest) mb.longest = gap;
    }
    mb.last_end = end;
    inc(&mb.captures);
    mb.baud = c->baud;
    if (c->overflow) {
        inc(&mb.overflow);
        error((struct mb_event){.ms = mb.active / 1000, .flags = MB_OVERFLOW});
        return false;
    }
    mb.observed += end - record_start;
    return true;
}
void mb_end(unsigned lost) {
    mb.lost += lost > UINT32_MAX - mb.lost ? UINT32_MAX - mb.lost : lost;
    pending.valid = false;
}
void mb_baseline(void) {
    for (unsigned i = 0; i < mb.regs; i++) {
        struct mb_reg *r = mb.reg + i;
        r->base = r->value;
        r->baseline = r->reads != 0;
    }
    mb.baseline = true;
}
static unsigned word(const uint8_t *p) {
    return p[0] * 256U + p[1];
}
static void update(unsigned id, bool input, unsigned offset, unsigned count, const uint8_t *data, char source,
                   uint64_t time) {
    if (!id || id > 247) return;
    for (unsigned j = 0; j < count; j++) {
        unsigned i = 0;
        while (i < mb.regs && (mb.reg[i].id != id || mb.reg[i].input != input || mb.reg[i].offset != offset + j))
            i++;
        if (i == MB_REGS) {
            inc(&mb.mapfull);
            continue;
        }
        struct mb_reg *r = mb.reg + i;
        if (i == mb.regs) {
            mb.regs++;
            r->id = id;
            r->input = input;
            r->offset = offset + j;
        }
        uint16_t v = word(data + 2 * j);
        r->source = source;
        if (source != 'R') r->write_source = source;
        if (source != 'R') {
            r->write = v;
            continue;
        }
        if (!r->reads) r->min = r->max = r->value = v;
        if (v != r->value) {
            inc(&r->changes);
            r->changed = time / 1000;
        }
        r->prev = r->value;
        r->value = v;
        if (v < r->min) r->min = v;
        if (v > r->max) r->max = v;
        r->time = time;
        inc(&r->reads);
    }
}
enum role { BAD, REQUEST, RESPONSE, BOTH, OTHER };
static bool range(const uint8_t *p, unsigned limit) {
    unsigned qty = word(p + 2);
    return qty && qty <= limit && word(p) + qty <= 65536;
}
// Only a unique request shape can seed a transaction. FC05/06 echoes and some bit reads
// can look identical in either direction on a passive two-wire tap.
static enum role classify(const uint8_t *p, unsigned n) {
    unsigned f = p[1];
    if (f & 128) return n == 5 && (f & 127) ? RESPONSE : BAD;
    bool req = false, rep = false;
    switch (f) {
    case 1:
    case 2:
    case 3:
    case 4:
        req = n == 8 && range(p + 2, f < 3 ? 2000 : 125);
        rep = n == 5U + p[2] && p[2] && (f < 3 || !(p[2] & 1));
        break;
    case 5:
    case 6:
        return n == 8 && (f == 6 || word(p + 4) == 0 || word(p + 4) == 0xff00) ? BOTH : BAD;
    case 15:
    case 16:
        if (n < 8 || !range(p + 2, f == 15 ? 1968 : 123)) return BAD;
        rep = n == 8;
        req = n == 9U + p[6] && p[6] == (f == 15 ? (word(p + 4) + 7) / 8 : word(p + 4) * 2);
        break;
    case 17:
        req = n == 4;
        rep = n >= 7 && n == 5U + p[2];
        break;
    case 23:
        req = n >= 15 && range(p + 2, 125) && range(p + 6, 121) && n == 13U + p[10] && p[10] == 2 * word(p + 8);
        rep = n == 5U + p[2] && p[2] && !(p[2] & 1);
        break;
    default:
        return f ? OTHER : BAD;
    }
    return req ? (rep ? BOTH : REQUEST) : (rep ? RESPONSE : BAD);
}
static bool matches(const uint8_t *q, const uint8_t *p) {
    if (q[0] != p[0] || q[1] != (p[1] & 127)) return false;
    if (p[1] & 128) return true;
    switch (q[1]) {
    case 1:
    case 2:
        return p[2] == (word(q + 4) + 7) / 8;
    case 3:
    case 4:
    case 23:
        return p[2] == 2 * word(q + 4);
    case 15:
    case 16:
        return !memcmp(q + 2, p + 2, 4);
    default:
        return q[1] == 17;
    }
}
static void timing(struct mb_device *d, uint32_t t) {
    inc(&mb.pairs);
    if (!d || d->pairs == UINT32_MAX) return;
    if (!d->pairs || t < d->min) d->min = t;
    if (t > d->max) d->max = t;
    d->last = t;
    d->sum += t;
    d->pairs++;
    inc(&d->hist[t < 5000 ? 0 : t < 10000 ? 1 : t < 20000 ? 2 : t < 50000 ? 3 : t < 100000 ? 4 : 5]);
}
void mb_accept(const uint8_t *p, unsigned n, unsigned flags, unsigned start, unsigned end) {
    bool have = pending.valid;
    pending.valid = false;
    if (!n || n > sizeof pending.data) return;
    unsigned id = p[0], f = n > 1 ? p[1] : 0;
    uint64_t time = record_start + (uint64_t)(us * start);
    struct mb_event e = {.ms = time / 1000, .len = n};
    memcpy(e.data, p, n < 8 ? n : 8);
    inc(&mb.frames);
    bool checked = n >= 4 && !(flags & (MB_CUT | MB_SHORT));
    if (checked) {
        inc(&mb.checked);
        e.got = p[n - 2] | p[n - 1] << 8;
        e.calc = 0xffff;
        for (unsigned i = 0; i < n - 2; i++)
            e.calc = modbus_crc(e.calc, p[i]);
        if (e.got != e.calc) flags |= MB_CRC;
    } else if (!(flags & MB_CUT))
        flags |= MB_SHORT;
    if (flags & MB_CRC) inc(&mb.crc);
    if (flags & MB_CUT) inc(&mb.cut);
    if (flags & MB_SHORT) inc(&mb.short_frame);
    // modbus_frames marks the final byte of a short record as a framing error.
    if ((flags & MB_PAR) || ((flags & MB_FRAME) && !(flags & MB_SHORT))) inc(&mb.uart);
    if (flags & MB_GAP) inc(&mb.gap);
    enum role role = flags ? BAD : classify(p, n);
    if (!flags && (role == BAD || id > 247 || (!id && f != 5 && f != 6 && f != 15 && f != 16))) {
        flags |= MB_LENGTH;
        inc(&mb.length);
    }
    struct mb_device *d = NULL;
    for (unsigned i = 0; i < mb.devices; i++)
        if (mb.dev[i].id == id) d = mb.dev + i;
    if (!flags && id && !d) {
        if (mb.devices == MB_DEVS)
            inc(&mb.devfull);
        else {
            d = &mb.dev[mb.devices++];
            d->id = id;
            d->first = e.ms;
        }
    }
    if (d) {
        inc(&d->frames);
        if (checked) inc(&d->checked);
        if (flags & MB_CRC) inc(&d->crc);
    }
    if (!flags) {
        inc(&mb.valid);
        if (d) {
            inc(&d->valid);
            d->seen = e.ms;
            inc(&d->fc[index_of(mb_codes, f & 127)]);
            if (role == REQUEST)
                inc(&d->requests);
            else if (role == RESPONSE)
                inc(&d->replies);
            else
                inc(&d->uncertain);
        }
        if (role == OTHER) flags |= MB_UNKNOWN;
        if (f & 128) {
            flags |= MB_EXCEPTION;
            inc(&mb.exceptions);
            if (d) {
                inc(&d->exceptions);
                inc(&d->ex[index_of(ex_codes, p[2])]);
            }
        }
        if (role == REQUEST && id && d) {
            memcpy(pending.data, p, n);
            pending.end = end;
            pending.valid = true;
            if (f == 16 || f == 23) {
                unsigned k = f == 16 ? 2 : 6;
                update(id, false, word(p + k), word(p + k + 2), p + k + 5, 'W', time);
            }
        } else if (role == BOTH && d && f == 6)
            update(id, false, word(p + 2), 1, p + 4, '?', time);
        else if (role == RESPONSE && have && start > pending.end && matches(pending.data, p)) {
            const uint8_t *q = pending.data;
            timing(d, (uint32_t)((start - pending.end - 1) * us + 0.5f));
            if (q[1] != 17) {
                e.offset = word(q + 2);
                e.qty = word(q + 4);
            }
            if (f == 16 || f == 23) {
                unsigned k = f == 16 ? 2 : 6;
                update(id, false, word(q + k), word(q + k + 2), q + k + 5, 'A', time);
            }
            if (f == 3 || f == 4 || f == 23) update(id, f == 4, e.offset, e.qty, p + 3, 'R', time);
        }
    }
    e.flags = flags;
    if (flags) error(e);
    mb.recent[mb.recent_head] = e;
    mb.recent_head = (mb.recent_head + 1) % MB_FRAMES;
    if (mb.recent_count < MB_FRAMES) mb.recent_count++;
}
