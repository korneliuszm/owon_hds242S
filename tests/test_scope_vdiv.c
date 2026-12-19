// scope.c's V/div ladder against stock's, emulated (vdiv_cases.h, tools/gen_vdiv_cases.py): for every ordered
// pair of the ten ranges, one or two channels on, positions and trigger setups, the front-end registers after the
// step and the attenuator relay's pulse (AE/7F high, 100 ms, 0x2A and 0x58, 400 ms, AE/7F low); then the trigger
// level each range keeps, its reply text and 33/34. Needs this unit's calibration record (skipped without it).
//   test_scope_vdiv <scenario index>|levels
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "oscfmt.h"
#include "stock_fmt.h"
#include "scope.h"

uint8_t rec_image[0x674];
static uint16_t regs[256];
static uint32_t now;
static int failures, checks;

#define LOG_MAX 512
static struct { uint8_t reg; uint16_t value; uint32_t at; } wlog[LOG_MAX];
static unsigned wn;

void fpga_write(uint8_t index, uint16_t value) {
    regs[index] = value;
    if (wn < LOG_MAX) {
        wlog[wn].reg = index;
        wlog[wn].value = value;
        wlog[wn++].at = now;
    }
}
uint16_t fpga_read(uint8_t index) { return index == 0x3B || index == 0x4E ? 1 : 0; }
uint32_t board_millis(void) { return now++; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }

#define CHECK(cond, ...)                           \
    do {                                           \
        checks++;                                  \
        if (!(cond)) {                             \
            failures++;                            \
            printf("%s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                   \
            printf("\n");                          \
        }                                          \
    } while (0)

#include "vdiv_cases.h"

static void apply(const struct vd_op *op) {
    switch (op->kind) {
    case 0: scope_set_display(2, true); break;
    case 1: scope_set_probe(op->a, op->b); break;
    case 2: scope_set_range_ch(op->a, op->b); break;
    case 3: scope_set_pos(op->a, op->b); break;
    case 4: scope_set_trigger_uv(op->a); break;
    case 5: scope_set_edge(true); break;
    default: scope_set_source(op->a); break;
    }
}

// Index of the first write of reg after from, or -1
static int find(unsigned from, uint8_t reg, int value) {
    for (unsigned i = from; i < wn; i++) {
        if (wlog[i].reg == reg && (value < 0 || wlog[i].value == value)) return (int)i;
    }
    return -1;
}

// Stock rewrites only 0x31 on an edge change, so the other channel's threshold band stays on the old side until its
// next level, V/div or position change; ours moves it at once (scope.c scope_set_edge): not compared then
static bool skip_level(const struct vd_step *st, uint8_t reg, bool edge_set) {
    return edge_set && (st->ch == 1 ? reg == 0x35 || reg == 0x36 : reg == 0x33 || reg == 0x34);
}

static void check_step(const char *name, unsigned n, const struct vd_step *st, bool edge_set) {
    bool pulse = (st->from >= 5) != (st->to >= 5);  // the attenuator bit of the walked channel changes
    wn = 0;
    uint32_t t0 = now;
    scope_set_range_ch(st->ch, st->to);
    uint32_t spent = now - t0;
    for (int i = 0; i < VD_NREG; i++) {
        if (skip_level(st, vd_regs[i], edge_set)) continue;
        CHECK(regs[vd_regs[i]] == st->r[i], "%s step %u (CH%d %d -> %d): reg %02X = %04X, stock %04X", name, n, st->ch,
              st->from, st->to, vd_regs[i], regs[vd_regs[i]], st->r[i]);
    }
    int ae = find(0, 0xAE, 1), f7 = find(0, 0x7F, 1);
    if (!pulse) {
        CHECK(ae < 0 && f7 < 0 && spent < 5, "%s step %u (%d -> %d): no pulse and no wait, got AE %d, %u ms", name, n,
              st->from, st->to, ae, spent);
        CHECK(find(0, 0xAE, -1) < 0 && find(0, 0x7F, -1) < 0, "%s step %u: AE/7F untouched", name, n);
        return;
    }
    int a2 = find(0, 0x2A, -1), g58 = find(0, 0x58, -1);
    int trim = find(0, st->ch == 1 ? 0x59 : 0x5A, -1), pos = find(0, st->ch == 1 ? 0x50 : 0x51, -1);
    int lv = find(0, st->ch == 1 ? 0x33 : 0x35, -1);
    CHECK(trim >= 0 && trim < ae && ae >= 0 && f7 == ae + 1 && a2 > f7 && g58 > a2 && pos > g58 && lv > pos,
          "%s step %u (CH%d %d -> %d): order trim %d, AE %d, 7F %d, 2A %d, 58 %d, pos %d, level %d", name, n, st->ch,
          st->from, st->to, trim, ae, f7, a2, g58, pos, lv);
    if (ae < 0 || a2 < 0) return;
    uint32_t wait = wlog[a2].at - wlog[ae].at;
    CHECK(wait >= st->wait && wait <= st->wait + 4U, "%s step %u: 2A %u ms after AE, stock %u", name, n, wait, st->wait);
    CHECK(find(0, 0xAE, 0) < 0, "%s step %u: AE still high after the step", name, n);
    // Ended by the poll about 400 ms after the 0x2A write (stock's 401), then both low
    uint32_t t2a = wlog[a2].at;
    now = t2a + 390;
    wn = 0;
    scope_relay_poll();
    CHECK(wn == 0, "%s step %u: AE ended early", name, n);
    now = t2a + 410;
    scope_relay_poll();
    CHECK(wn == 2 && wlog[0].reg == 0xAE && wlog[0].value == 0 && wlog[1].reg == 0x7F && wlog[1].value == 0,
          "%s step %u: AE/7F low after 410 ms: %u writes", name, n, wn);
    CHECK(st->hold >= 400 && st->hold <= 500, "%s step %u: stock held it %u ms", name, n, st->hold);
    scope_relay_poll();
    CHECK(wn == 2, "%s step %u: the end is written once", name, n);
}

static int run_scenario(unsigned i) {
    const struct vd_scen *sc = &vd_scens[i];
    scope_init();
    scope_set_probe(1, 1);  // stock's emulated steps are at 1X (the firmware's default is 10X)
    scope_set_probe(2, 1);
    now += 1000;
    for (unsigned k = 0; k < sc->nops; k++) apply(&sc->ops[k]);
    now += 1000;
    scope_relay_poll();  // an op may have pulsed
    bool edge_set = false;
    for (unsigned k = 0; k < sc->nops; k++) edge_set = edge_set || sc->ops[k].kind == 5;
    for (unsigned k = 0; k < sc->nsteps; k++) check_step(sc->name, k, &sc->steps[k], edge_set);
    printf("%s: %u steps, %d checks, %d failed\n", sc->name, sc->nsteps, checks, failures);
    return failures ? 1 : 0;
}

static int run_levels(void) {
    scope_init();
    scope_set_probe(1, 1);
    scope_set_probe(2, 1);
    for (unsigned i = 0; i < sizeof vd_levels / sizeof vd_levels[0]; i++) {
        const struct vd_level *lv = &vd_levels[i];
        struct scope_channel c;
        scope_channel(1, &c);
        if (c.range != lv->range) {
            scope_set_range_ch(1, lv->range);
            now += 600;
            scope_relay_poll();
        }
        scope_set_trigger_uv(lv->req_uv);
        struct scope_trigger t;
        scope_trigger(&t);
        CHECK(t.level_uv == lv->kept_uv, "range %d, %d uV: kept %lld uV, stock %d", lv->range, lv->req_uv,
              (long long)t.level_uv, lv->kept_uv);
        CHECK(regs[0x33] == lv->r33 && regs[0x34] == lv->r34, "range %d, %d uV: 33/34 %04X %04X, stock %04X %04X",
              lv->range, lv->req_uv, regs[0x33], regs[0x34], lv->r33, lv->r34);
        char buf[32];
        scpi_out_t o = {.buf = buf, .cap = sizeof buf - 1};
        stock_level(&o, t.level_uv);
        buf[o.len] = 0;
        CHECK(!strcmp(buf, lv->text), "range %d, %d uV: reply %s, stock %s", lv->range, lv->req_uv, buf, lv->text);
    }
    printf("levels: %zu cases, %d checks, %d failed\n", sizeof vd_levels / sizeof vd_levels[0], checks, failures);
    return failures ? 1 : 0;
}

int main(int argc, char **argv) {
    FILE *f = fopen(FLASH_DUMP, "rb");
    if (!f || fseek(f, 0x7D800, SEEK_SET) || fread(rec_image, 1, sizeof rec_image, f) != sizeof rec_image) {
        printf("SKIP: no calibration record in %s\n", FLASH_DUMP);
        return 77;
    }
    fclose(f);
    if (argc > 1 && !strcmp(argv[1], "levels")) return run_levels();
    unsigned i = argc > 1 ? (unsigned)atoi(argv[1]) : 0;
    if (i >= sizeof vd_scens / sizeof vd_scens[0]) {
        printf("no scenario %u\n", i);
        return 2;
    }
    return run_scenario(i);
}
