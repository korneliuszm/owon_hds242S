// SPDX-License-Identifier: GPL-3.0-or-later
#include "command.h"

#include <stdio.h>
#include <string.h>

static const struct {
    const char *name, *text, *what;
} presets[] = {
    {"write", "S50W+ 12+ 34+ 56+P", "a write; 'script write N' sends N bytes from 10 up, 1 to 32"},
    {"read", "S50R+ 20+ 21+ 22-P", "a read, the last byte refused; 'script read N' as write, from 20 up"},
    {"ack", "S50W+P", "an address that answers"},
    {"nack", "S51W-P", "an address nobody answers"},
    {"restart", "S50W+ 10+ S50R+ 21+ 22-P", "a write, a repeated START and a read"},
    {"ten", "S7AW+ A5+ 5A+P", "10-bit address 2A5, then the byte 5A"},
    {"count", "S50W+ #+P", "a byte that counts up"},
    {"stretch", "S50W+ ~20 12+ ~50 34+P", "SCL held low 20 and 50 us longer"},
    {"spike", "S50W+ ^D12+ ^C34+ 56+P", "29 ns spikes: on SDA while SCL is high, on SCL while it is low"},
    {"split", "S50W+ 12+P S50W+ 34+P", "two bytes with a STOP between them"},
    {"cut", "S50W+ 12/4P S50W+ 34+P", "a byte ended by a STOP after 4 bits"},
    {"uart", "U55 U41 U0D", "no I2C: UART frames (8N1) on SDA at the speed set"},
};
#define PRESETS (sizeof presets / sizeof presets[0])

static const char help[] =
    "id | status | list | help\n"
    "speed HZ          10000 to 3400000 (open drain to 100000)\n"
    "mode pushpull|opendrain\n"
    "swap on|off       SDA on SCL's pin and SCL on SDA's\n"
    "pause US          after each transaction, 0 to 100000\n"
    "script NAME [N]   a script of the list\n"
    "send TEXT         a script of your own, e.g. send S50W+ 12+ S50R+ 34-P\n"
    "run | once | stop\n"
    "leave             back to the firmware in the flash";

static void say(char *reply, size_t size, const char *head, const char *text) { snprintf(reply, size, "%s%s", head, text); }

static const char *build(struct source *s, const struct pat_script *script, const struct pat_cfg *cfg, uint32_t number) {
    s->words = pat_build(script, cfg, number, s->word, PAT_WORDS);
    return s->words ? NULL : "longer than the pattern memory";
}

static const char *take_script(struct source *s, const char *text) {
    struct pat_script script;
    const char *wrong = strlen(text) < PAT_TEXT ? pat_parse(text, &script) : "too long";
    if (!wrong) wrong = build(s, &script, &s->cfg, 0);
    if (wrong) return wrong;
    s->script = script;
    snprintf(s->text, sizeof s->text, "%s", text);
    s->count = 0;
    return NULL;
}

static const char *take_cfg(struct source *s, const struct pat_cfg *cfg) {
    if (cfg->open_drain && cfg->speed > PAT_SPEED_OD_MAX) return "open drain goes to 100000: set the speed first";
    const char *wrong = build(s, &s->script, cfg, s->count);
    if (!wrong) s->cfg = *cfg;
    return wrong;
}

// Digits only, 0 to max; false for anything else
static bool number(const char *p, uint32_t max, uint32_t *v) {
    uint32_t n = 0;
    if (!*p) return false;
    for (; *p; p++) {
        if (*p < '0' || *p > '9' || n > max / 10) return false;
        n = n * 10 + (uint32_t)(*p - '0');
    }
    *v = n;
    return n <= max;
}

// NAME, or "write N" and "read N"
static const char *take_preset(struct source *s, const char *arg) {
    const char *space = strchr(arg, ' ');
    size_t len = space ? (size_t)(space - arg) : strlen(arg);
    for (unsigned i = 0; i < PRESETS; i++) {
        if (strlen(presets[i].name) != len || memcmp(presets[i].name, arg, len) != 0) continue;
        if (!space) return take_script(s, presets[i].text);
        uint32_t n;
        if (i > 1 || !number(space + 1, 32, &n) || !n) return "only write and read take a number, 1 to 32";
        char text[16 + 32 * 4];
        int at = snprintf(text, sizeof text, "S50%c+", i ? 'R' : 'W');
        for (uint32_t k = 0; k < n; k++) {
            at += snprintf(text + at, sizeof text - (size_t)at, " %02X%c", (unsigned)((i ? 0x20 : 0x10) + k), i && k + 1 == n ? '-' : '+');
        }
        snprintf(text + at, sizeof text - (size_t)at, "P");
        return take_script(s, text);
    }
    return "no such script: see list";
}

static const char *set(struct source *s, const char *line, bool *known) {
    static const struct {
        const char *word, *arg;
    } fixed[] = {{"mode ", "pushpull"}, {"mode ", "opendrain"}, {"swap ", "off"}, {"swap ", "on"}};
    struct pat_cfg cfg = s->cfg;
    uint32_t v;
    *known = true;
    if (!strncmp(line, "speed ", 6)) {
        if (!number(line + 6, PAT_SPEED_MAX, &v) || v < PAT_SPEED_MIN) return "10000 to 3400000";
        cfg.speed = v;
        return take_cfg(s, &cfg);
    }
    if (!strncmp(line, "pause ", 6)) {
        if (!number(line + 6, PAT_PAUSE_US_MAX, &v)) return "0 to 100000";
        cfg.pause_us = v;
        return take_cfg(s, &cfg);
    }
    for (unsigned i = 0; i < 4; i++) {
        if (strncmp(line, fixed[i].word, 5) != 0 || strcmp(line + 5, fixed[i].arg) != 0) continue;
        *(i < 2 ? &cfg.open_drain : &cfg.swap) = i & 1U;
        return take_cfg(s, &cfg);
    }
    if (!strncmp(line, "script ", 7)) return take_preset(s, line + 7);
    if (!strncmp(line, "send ", 5)) return take_script(s, line + 5);
    *known = false;
    return "unknown: see help";
}

static void status(const struct source *s, const struct src_hw *hw, char *reply, size_t size) {
    static const char *const states[] = {"idle", "run", "once", "stopping"};
    char last[PAT_TEXT] = "";
    unsigned lines = hw->lines();
    if (s->count) pat_text(&s->script, s->count - 1, last, sizeof last);
    // The speed as sent: the clock over whole clocks a bit
    snprintf(reply, size, "ok state=%s mode=%s speed=%lu actual=%lu swap=%s pause=%lu scl=%u sda=%u count=%lu script=\"%s\" last=\"%s\"",
             states[s->state], s->cfg.open_drain ? "opendrain" : "pushpull", (unsigned long)s->cfg.speed,
             (unsigned long)(PAT_CLK_HZ / pat_bit_clocks(s->cfg.speed)), s->cfg.swap ? "on" : "off", (unsigned long)s->cfg.pause_us,
             lines & 1U, lines >> 1 & 1U, (unsigned long)s->count, s->text, last);
}

void src_command(struct source *s, const struct src_hw *hw, const char *line, char *reply, size_t size) {
    if (!strcmp(line, "id")) {
        snprintf(reply, size, "ok FreeHDS-I2C-source %s %s clock=%lu", SRC_VERSION, hw->pins, (unsigned long)PAT_CLK_HZ);
    } else if (!strcmp(line, "status")) {
        status(s, hw, reply, size);
    } else if (!strcmp(line, "help")) {
        say(reply, size, help, "\nok");
    } else if (!strcmp(line, "list")) {
        size_t n = 0;
        for (unsigned i = 0; i < PRESETS && n < size; i++) {
            n += (size_t)snprintf(reply + n, size - n, "%-8s %-26s %s\n", presets[i].name, presets[i].text, presets[i].what);
        }
        if (n < size) say(reply + n, size - n, "ok", "");
    } else if (!strcmp(line, "stop")) {
        if (s->state != SRC_IDLE) s->state = SRC_STOPPING;
        say(reply, size, "ok", "");
    } else if (s->state != SRC_IDLE) {
        say(reply, size, "error ", "busy: stop first, until status says idle");
    } else if (!strcmp(line, "run") || !strcmp(line, "once")) {
        s->state = line[0] == 'r' ? SRC_RUN : SRC_ONCE;
        hw->start(s);
        say(reply, size, "ok", "");
    } else if (!strcmp(line, "leave")) {
        hw->leave();
        say(reply, size, "ok", "");
    } else {
        bool known;
        const char *wrong = set(s, line, &known);
        if (wrong && known) build(s, &s->script, &s->cfg, s->count);  // the pattern as it was
        say(reply, size, wrong ? "error " : "ok", wrong ? wrong : "");
    }
}

void src_init(struct source *s) {
    memset(s, 0, sizeof *s);
    s->cfg = (struct pat_cfg){.speed = 100000, .pause_us = 1000};
    take_script(s, presets[0].text);
}

bool src_sent(struct source *s) {
    s->count++;
    if (pat_counts(&s->script)) build(s, &s->script, &s->cfg, s->count);
    if (s->state == SRC_RUN) return true;
    s->state = SRC_IDLE;
    return false;
}

void src_dropped(struct source *s) { s->state = SRC_IDLE; }
