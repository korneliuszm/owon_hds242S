// SPDX-License-Identifier: GPL-3.0-or-later
#include "pattern.h"

#include <stdio.h>
#include <string.h>

// --- the script --------------------------------------------------------------------------------------------

static int nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int hex2(const char *p) {
    int h = nibble(p[0]);
    int l = h < 0 ? -1 : nibble(p[1]);
    return l < 0 ? -1 : h << 4 | l;
}

const char *pat_parse(const char *p, struct pat_script *s) {
    memset(s, 0, sizeof *s);
    struct pat_item next = {.bits = 8};  // what the characters so far say of the next byte
    bool open = false;                   // a transaction is under way
    bool cut = false;                    // its last byte was cut short: START or STOP must follow
    for (; *p; p++) {
        if (*p == ' ') continue;
        if (*p == 'S') {
            if (next.start) return "S needs an address after it";
            next.start = true;
            continue;
        }
        if (*p == 'P') {
            if (!open || next.start || next.stretch_us || next.spike_sda || next.spike_scl) return "P has no byte before it";
            s->item[s->n - 1].stop = true;
            open = cut = false;
            continue;
        }
        if (*p == '~') {
            uint32_t us = 0;
            while (p[1] >= '0' && p[1] <= '9' && us <= PAT_STRETCH_US_MAX) us = us * 10 + (uint32_t)(*++p - '0');
            if (!us || us > PAT_STRETCH_US_MAX) return "~ needs 1 to 10000 us";
            next.stretch_us = (uint16_t)us;
            continue;
        }
        if (*p == '^') {
            p++;
            if (*p != 'D' && *p != 'C') return "^ needs D (SDA) or C (SCL)";
            *(*p == 'D' ? &next.spike_sda : &next.spike_scl) = true;
            continue;
        }
        if (s->n == PAT_ITEMS) return "more than 64 bytes";
        if (*p == 'U') {
            int v = hex2(p + 1);
            if (v < 0) return "U needs two hex digits";
            if (open || next.start || next.stretch_us || next.spike_sda || next.spike_scl) return "U only outside a transaction";
            p += 2;
            next.uart = true;
            next.value = (uint8_t)v;
        } else {
            if (!open && !next.start) return "a transaction begins with S";
            if (cut && !next.start) return "a byte cut short needs S or P after it";
            if (*p == '#') {
                if (next.start) return "the address can't count";
                next.count = true;
            } else {
                int v = hex2(p);
                if (v < 0) return "not a byte in hex";
                p++;
                next.value = (uint8_t)v;
            }
            if (next.start) {
                p++;
                if (*p != 'W' && *p != 'R') return "S needs an address and W or R";
                if (next.value > 0x7F) return "an address is 00 to 7F";
                next.value = (uint8_t)(next.value << 1 | (*p == 'R'));
                next.addr = true;
            }
            p++;
            if (*p == '+' || *p == '-') {
                next.ack = *p == '+';
            } else if (*p == '/' && p[1] >= '1' && p[1] <= '7') {
                next.bits = (uint8_t)(*++p - '0');
                if (next.bits < 4 && (next.spike_sda || next.spike_scl)) return "a spike needs 4 bits";
            } else {
                return "a byte needs + (ACK), - (NACK) or /1 to /7 (cut short)";
            }
            open = true;
            cut = next.bits < 8;
        }
        s->item[s->n++] = next;
        next = (struct pat_item){.bits = 8};
    }
    if (!s->n) return "empty";
    if (open || next.start || next.stretch_us || next.spike_sda || next.spike_scl) return "a script ends with P";
    return NULL;
}

bool pat_counts(const struct pat_script *s) {
    for (unsigned i = 0; i < s->n; i++) {
        if (s->item[i].count) return true;
    }
    return false;
}

static uint8_t value_of(const struct pat_item *m, uint32_t number) { return m->count ? (uint8_t)number : m->value; }

size_t pat_text(const struct pat_script *s, uint32_t number, char *out, size_t size) {
    size_t n = 0;
    out[0] = 0;
    for (unsigned i = 0; i < s->n && n + 12 < size; i++) {  // 12: more than the longest of them
        const struct pat_item *m = &s->item[i];
        unsigned v = value_of(m, number);
        n += (size_t)snprintf(out + n, size - n, "%s%s%s%02X%s", i ? " " : "", m->uart ? "U" : "", m->start ? "S" : "",
                              m->addr ? v >> 1 : v, !m->addr ? "" : v & 1U ? "R" : "W");
        if (m->uart) continue;
        if (m->bits < 8) n += (size_t)snprintf(out + n, size - n, "/%u", (unsigned)m->bits);
        else n += (size_t)snprintf(out + n, size - n, "%s", m->ack ? "+" : "-");
        if (m->stop) n += (size_t)snprintf(out + n, size - n, "P");
    }
    return n;
}

// --- its levels and times -----------------------------------------------------------------------------------

struct build {
    uint32_t *word;
    unsigned n, max;
    uint32_t flip;  // open drain: a 1 pulls low
    bool swap, full;
    unsigned level;  // the step under way
    uint64_t clocks;
};

static void flush(struct build *b) {
    if (!b->clocks) return;
    uint32_t v = b->swap ? (b->level & PAT_SCL ? PAT_SDA : 0) | (b->level & PAT_SDA ? PAT_SCL : 0) : b->level;
    if (b->n == b->max || b->clocks < PAT_MIN_CLOCKS || b->clocks - PAT_MIN_CLOCKS > UINT32_MAX >> 2) b->full = true;
    else b->word[b->n++] = (uint32_t)(b->clocks - PAT_MIN_CLOCKS) << 2 | (v ^ b->flip);
    b->clocks = 0;
}

static void put(struct build *b, bool scl, bool sda, uint64_t clocks) {
    unsigned level = (scl ? PAT_SCL : 0U) | (sda ? PAT_SDA : 0U);
    if (level != b->level) flush(b);
    b->level = level;
    b->clocks += clocks;
}

uint32_t pat_bit_clocks(uint32_t speed) { return (PAT_CLK_HZ + speed / 2) / speed; }

static uint64_t us_clocks(uint32_t us) { return (uint64_t)us * (PAT_CLK_HZ / 1000000U); }

// A bit's shares, by the I2C standard's times as remembered (UM10204, not opened for this): SCL high 45 %, SDA changes a
// sixth after SCL falls, 60 % about START and STOP. At 3.4 MHz: high 127 ns, low 167, change after 49, START hold 176
unsigned pat_build(const struct pat_script *s, const struct pat_cfg *c, uint32_t number, uint32_t *word, unsigned max) {
    uint32_t bit = pat_bit_clocks(c->speed), high = bit * 9 / 20, hold = bit / 6, setup = bit - high - hold, edge = bit * 3 / 5;
    uint32_t spike = PAT_SPIKE_CLOCKS;
    struct build b = {.word = word, .max = max, .flip = c->open_drain ? PAT_SCL | PAT_SDA : 0, .swap = c->swap,
                      .level = PAT_SCL | PAT_SDA};
    bool sda = true, open = false;
    put(&b, 1, 1, bit);
    for (unsigned i = 0; i < s->n; i++) {
        const struct pat_item *m = &s->item[i];
        unsigned v = value_of(m, number);
        if (m->uart) {
            put(&b, 1, 0, bit);
            for (int k = 0; k < 8; k++) put(&b, 1, v >> k & 1U, bit);
            put(&b, 1, 1, bit);
            continue;
        }
        if (m->start) {
            if (open) {  // repeated: SDA back up while SCL is low
                put(&b, 0, sda, hold);
                put(&b, 0, 1, setup);
                put(&b, 1, 1, edge);
            }
            put(&b, 1, 0, edge);
            sda = false;
            open = true;
        }
        for (int k = 0; k < (m->bits < 8 ? m->bits : 9); k++) {
            bool d = k < 8 ? v >> (7 - k) & 1U : !m->ack;
            uint32_t low = setup;
            put(&b, 0, sda, hold);
            if (k == 0) put(&b, 0, d, us_clocks(m->stretch_us));
            if (k == 2 && m->spike_scl) {
                put(&b, 0, d, (setup - spike) / 2);
                put(&b, 1, d, spike);
                low = setup - spike - (setup - spike) / 2;
            }
            put(&b, 0, d, low);
            if (k == 2 && m->spike_sda) {
                put(&b, 1, d, (high - spike) / 2);
                put(&b, 1, !d, spike);
                put(&b, 1, d, high - spike - (high - spike) / 2);
            } else {
                put(&b, 1, d, high);
            }
            sda = d;
        }
        if (m->stop) {
            put(&b, 0, sda, hold);
            put(&b, 0, 0, setup);
            put(&b, 1, 0, edge);
            put(&b, 1, 1, bit);
            sda = true;
            open = false;
        }
    }
    put(&b, 1, 1, us_clocks(c->pause_us));
    flush(&b);
    return b.full ? 0 : b.n;
}
