#include "mbdiag.h"
#include "scpi.h"

#define ROOT ":DECode:MODBus:DIAGnostic:"
enum {
    STATE,
    HOLD,
    RESET,
    BASE,
    SUMMARY,
    LIST,
    DEVICE,
    TIMING,
    ERRORS,
    MAP,
    CAPTURE,
    ID,
    FC,
    TYPE,
    FORMAT,
    ADDR,
    CHANGED,
    SHOW
};
static unsigned *setting(unsigned k) {
    unsigned *opts[] = {&mb_opt.id, &mb_opt.fc, &mb_opt.input, &mb_opt.format, &mb_opt.reference, &mb_opt.changed};
    return opts[k - ID];
}
static int set(const scpi_req_t *q) {
    unsigned k = (uintptr_t)q->ctx;
    if (k == BASE || k == RESET) {
        if (*q->params) return -108;
        if (k == BASE)
            mb_baseline();
        else if (!mb_start())
            return -221;
    } else if (k >= ID && k <= CHANGED) {
        static const unsigned limit[] = {247, 127, 1, 2, 1, 1};
        long v;
        if (!scpi_param_long(q->params, &v) || v < 0 || (unsigned long)v > limit[k - ID]) return -222;
        *setting(k) = (unsigned)v;
    } else {
        bool on;
        if (!scpi_param_bool(q->params, &on)) return -224;
        if (k == STATE) {
            if (!on)
                mb_set(MB_STOPPED);
            else if (mb.state == MB_HOLD)
                mb_set(MB_WAIT);
            else if (!mb_active() && !mb_start())
                return -221;
        } else if (k == SHOW) {
            if (!on)
                mb_visible = false;
            else if (decode_proto() == DECODE_MODBUS)
                mb_open();
            else
                return -221;
        } else {
            if (!mb_active() && mb.state != MB_HOLD) return -221;
            mb_set(on ? MB_HOLD : MB_WAIT);
        }
    }
    return SCPI_OK;
}
static void number(scpi_out_t *out, uint64_t v) {
    char buf[21];
    unsigned n = sizeof buf;
    do {
        buf[--n] = '0' + v % 10;
        v /= 10;
    } while (v);
    scpi_out_bytes(out, buf + n, sizeof buf - n);
}
#define NUM(v) number(out, (v))
#define COL(v)                                                                                                         \
    do {                                                                                                               \
        scpi_out_str(out, ",");                                                                                        \
        NUM(v);                                                                                                        \
    } while (0)
static void coverage(scpi_out_t *out) {
    int c = mb_coverage();
    if (c < 0)
        scpi_out_str(out, "NA");
    else {
        NUM(c / 10);
        scpi_out_str(out, ".");
        NUM(c % 10);
    }
}
static bool arg(const char **s, unsigned limit, unsigned *v) {
    char tok[20];
    long i;
    if (!scpi_param_next(s, tok, sizeof tok) || !scpi_param_long(tok, &i) || i < 0 || (unsigned long)i > limit)
        return false;
    *v = (unsigned)i;
    return true;
}
static int query(const scpi_req_t *q, scpi_out_t *out) {
    unsigned k = (uintptr_t)q->ctx;
    const char *s = q->params;
    if (*s && (k < DEVICE || k > MAP)) return -108;
    if (k == STATE)
        scpi_out_str(out, mb_states[mb.state]);
    else if (k == HOLD)
        NUM(mb.state == MB_HOLD);
    else if (k == SHOW)
        NUM(mb_visible);
    else if (k >= ID)
        NUM(*setting(k));
    else if (k == SUMMARY) {
        NUM(mb.frames);
        COL(mb.valid);
        COL(mb.crc);
        COL(mb.uart);
        COL(mb.exceptions);
        COL(mb.cut);
        COL(mb.devices);
        COL(mb.pairs);
        scpi_out_str(out, ",");
        coverage(out);
    } else if (k == CAPTURE) {
        NUM(mb.active);
        COL(mb.observed);
        COL(mb.active - mb.observed);
        COL(mb.captures);
        COL(mb.gaps);
        COL(mb.longest);
        COL(mb.lost);
        COL(mb.overflow);
        COL(mb.devfull);
        COL(mb.mapfull);
        COL(mb.checked);
        COL(mb.gap);
        COL(mb.short_frame);
        COL(mb.length);
    } else if (k == LIST) {
        if (!mb.devices) scpi_out_str(out, "NONE");
        for (unsigned i = 0; i < mb.devices; i++) {
            if (i) scpi_out_str(out, ",");
            NUM(mb.dev[i].id);
        }
    } else {
        unsigned id = 0, offset, count, input = 0;
        if (k != ERRORS && (!arg(&s, 247, &id) || !id)) return -222;
        if (k == DEVICE || k == TIMING) {
            if (*s) return -108;
            for (unsigned i = 0; i < mb.devices; i++) {
                const struct mb_device *d = mb.dev + i;
                if (d->id != id) continue;
                if (k == DEVICE) {
                    NUM(id);
                    COL(d->frames);
                    COL(d->valid);
                    COL(d->crc);
                    COL(d->checked);
                    COL(d->exceptions);
                    COL(d->requests);
                    COL(d->replies);
                    COL(d->uncertain);
                    COL(d->first);
                    COL(d->seen);
                    for (unsigned j = 0; j < 11; j++)
                        COL(d->fc[j]);
                    for (unsigned j = 0; j < 10; j++)
                        COL(d->ex[j]);
                } else {
                    NUM(d->pairs);
                    if (d->pairs) {
                        COL(d->min);
                        COL(d->sum / d->pairs);
                        COL(d->max);
                        COL(d->last);
                    } else
                        scpi_out_str(out, ",NA,NA,NA,NA");
                    for (unsigned j = 0; j < 6; j++)
                        COL(d->hist[j]);
                }
                return SCPI_OK;
            }
            return -222;
        }
        if (k == MAP) {
            char tok[16];
            static const char *const types[] = {"HOLD", "INPUT", NULL};
            if (!scpi_param_next(&s, tok, sizeof tok)) return -109;
            int t = scpi_param_choice(tok, types);
            if (t < 0) return -224;
            input = t;
        }
        if (!arg(&s, MB_REGS, &offset) || !arg(&s, 8, &count) || !count || *s) return -222;
        unsigned written = 0;
        for (unsigned i = 0; i < (k == MAP ? mb.regs : mb.errors) && written < count; i++) {
            const struct mb_reg *r = mb.reg + i;
            if (k == MAP && (r->id != id || r->input != input)) continue;
            if (offset) {
                offset--;
                continue;
            }
            // Return a short page before the shared 512-byte buffer fills.
            if (out->len + 130 > out->cap) break;
            if (written++) scpi_out_str(out, ";");
            if (k == MAP) {
                NUM(id);
                COL(input);
                COL(r->offset);
                if (r->reads) {
                    COL(r->value);
                    COL(r->prev);
                    COL(r->min);
                    COL(r->max);
                } else
                    scpi_out_str(out, ",NA,NA,NA,NA");
                COL(r->reads);
                COL(r->changes);
                COL(r->time);
                scpi_out_str(out, ",");
                scpi_out_bytes(out, &r->source, 1);
                COL(r->write);
                if (r->baseline)
                    COL(r->base);
                else
                    scpi_out_str(out, ",NA");
                scpi_out_str(out, ",");
                if (r->write_source)
                    scpi_out_bytes(out, &r->write_source, 1);
                else
                    scpi_out_str(out, "-");
            } else {
                const struct mb_event *e = mb.err + (mb.head + MB_ERRORS - 1 - i) % MB_ERRORS;
                NUM(e->ms);
                COL(e->flags);
                COL(e->len);
                COL(e->got);
                COL(e->calc);
                COL(e->offset);
                COL(e->qty);
                for (unsigned j = 0; j < 8; j++)
                    COL(e->data[j]);
            }
        }
        if (!written) scpi_out_str(out, "NONE");
    }
    return SCPI_OK;
}
#define CMD(name, key, write, read) {ROOT name, write, read, (void *)(uintptr_t)key}
void mb_register(void) {
    static const scpi_cmd_t commands[] = {
        CMD("STATe", STATE, set, query),    CMD("HOLD", HOLD, set, query),        CMD("RESet", RESET, set, NULL),
        CMD("BASEline", BASE, set, NULL),   CMD("SUMMary", SUMMARY, NULL, query), CMD("LIST", LIST, NULL, query),
        CMD("DEVice", DEVICE, NULL, query), CMD("TIMing", TIMING, NULL, query),   CMD("ERRors", ERRORS, NULL, query),
        CMD("MAP", MAP, NULL, query),       CMD("CAPture", CAPTURE, NULL, query), CMD("ID", ID, set, query),
        CMD("FC", FC, set, query),          CMD("TYPE", TYPE, set, query),        CMD("FORMat", FORMAT, set, query),
        CMD("ADDRess", ADDR, set, query),   CMD("CHANGed", CHANGED, set, query),  CMD("SHOW", SHOW, set, query)};
    SCPI_REGISTER(commands);
}
