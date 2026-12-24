// gwstore.c and gwinstall.c on both fake chips (the data flash's and the FPGA's), and their commands: an FPGA image sent,
// stored and installed, stock put back, every refusal, and the power cut at any step of each: stock's image is always left
// whole in a slot, the FPGA finds one valid image, and the same install run again ends well.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crc32.h"
#include "dataflash.h"
#include "deepread.h"
#include "fake_dataflash.h"
#include "fake_fpgaflash.h"
#include "gateware_scpi.h"
#include "gwauto.h"
#include "gwinstall.h"
#include "gwstore.h"
#include "scpi.h"
#include "stockfat.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

#define LEN 60001U
static uint8_t stock[FF_SLOT], ours[LEN], old[FF_SLOT];  // old: an earlier image of ours
static uint32_t stock_crc;
static struct gws_info info;
static const char *why_not;
static uint32_t now_ms;
static const char *blocked(void) { return why_not; }
static int8_t buffer[DEEP_LEN];
int8_t *deep_buffer(void) { return buffer; }

static void boot(void) {  // power back on, both chips
    c.dead = c.wel = c.selected = c.held = false;
    c.busy_until = c.now;
    c.budget = -1;
    fd_power_cycle();
    ff_init(&bus, hold);
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
    gwi_init(blocked, stock_crc);
    why_not = NULL;
}

static void fresh(void) {  // stock's FPGA image and nothing else
    memset(mem, 0xFF, sizeof mem);
    memcpy(mem, stock, sizeof stock);
    memset(&c, 0, sizeof c);
    c.id = FF_JEDEC;
    fd_reset();
    fd_stock_volume(4096, 1);
    boot();
}

static struct gws_status store_run(void) {
    struct gws_status st;
    for (long i = 0; i < 1000000L; i++) {
        gws_status(&st);
        if (st.state != GWS_BUSY) return st;
        fd.now_ns += 1000000U;
        gws_poll(now_ms);
        gwauto_poll(now_ms);  // nothing before test_auto
    }
    CHECK(!"the transfer never ended");
    return st;
}

static bool store(void) {
    if (!gws_begin(&info) || store_run().state != GWS_RECEIVING) return false;
    for (uint32_t at = 0; at < info.len;) {
        uint32_t n = 1U + rnd() % GWS_PUT_MAX;
        if (n > info.len - at) n = info.len - at;
        if (!gws_put(at, ours + at, n)) return false;
        at += n;
    }
    return gws_end() && store_run().state == GWS_DONE;
}

static struct gwi_status run(void) {
    struct gwi_status st;
    int last = 0;
    for (long i = 0; i < 2000000L; i++) {
        gwi_status(&st);
        CHECK(st.permille >= last && st.permille <= 1000);
        last = st.permille;
        if (st.state != GWI_BUSY) return st;
        c.now += 1000U;
        ff_poll();
        gwi_poll();
    }
    CHECK(!"the install never ended");
    return st;
}

static bool install(enum gwi_target t) { return !gwi_start(t) && run().state == GWI_DONE; }
static bool is(uint32_t slot, const uint8_t *img, uint32_t len) { return memcmp(mem + slot, img, len) == 0; }
static bool starts(uint32_t slot) { return memcmp(mem + slot + 0x20, "\xCC\x55\xAA\x33", 4) == 0; }
static bool quiet(void) { return c.outside == 0 && c.wrong == 0 && fd_clean_gw(); }

static void test_store(void) {
    struct gws_info i;
    struct gws_status st;
    fresh();
    CHECK(!gws_info(&i));  // stock's leftovers are no header
    CHECK(!gws_begin(&(struct gws_info){FF_START_LEN - 1U, 0, 0, 1}) && !gws_begin(&(struct gws_info){FF_SLOT + 1U, 0, 0, 1}));
    CHECK(store() && gws_info(&i) && !memcmp(&i, &info, sizeof i));
    CHECK(memcmp(fd_mem + DF_GW_IMAGE, ours, LEN) == 0);
    boot();
    CHECK(gws_info(&i) && i.build == info.build);
    CHECK(gws_begin(&info) && !gws_info(&i) && store_run().state == GWS_RECEIVING);  // a new one: the old one is gone at once
    CHECK(!gws_put(1, ours, 10) && !gws_put(0, ours, 0) && !gws_put(0, ours, GWS_PUT_MAX + 1U) && !gws_end());
    CHECK(gws_put(0, ours, 100) && !gws_put(0, ours, 100));
    boot();
    CHECK(!gws_info(&i));
    struct gws_info right = info;
    info.crc ^= 1U;
    CHECK(!store());
    gws_status(&st);
    CHECK(st.state == GWS_FAILED && !strcmp(st.why, "wrong CRC") && !gws_info(&i));
    info = right;
    ours[0x21] ^= 1U;  // right CRC, no image
    info.crc = crc32(0, ours, LEN);
    CHECK(!store() && !gws_info(&i));
    ours[0x21] ^= 1U;
    info = right;
    info.len = FF_SLOT;  // the longest: up to the area's end and not past it
    CHECK(gws_begin(&info) && store_run().state == GWS_RECEIVING);
    info = right;
    for (uint32_t a = DF_GW_BASE; a < DF_GW_MARKS; a++) {
        if (fd_mem[a] != 0xFF) {
            CHECK(!"not erased");
            break;
        }
    }
    fd.protect = true;
    CHECK(!store() && !gws_info(&i));  // blank: no erase needed, but the programs fail
    fd.protect = false;
    CHECK(quiet());
}

// Stock's FAT decides before the first erase: volumes of every cluster size, a file at each edge of the range
static void test_stock_files(void) {
    static const uint32_t shapes[][2] = {{4096, 1}, {4096, 4}, {512, 1}, {512, 8}, {1024, 2}, {2048, 1}, {512, 64}};
    const uint32_t lo = DF_GW_BASE, hi = DF_MLOG_BASE;
    struct gws_info i;
    struct gws_status st;
    for (unsigned k = 0; k < sizeof shapes / sizeof shapes[0]; k++) {
        fresh();
        fd_stock_volume(shapes[k][0], shapes[k][1]);
        CHECK(stockfat_range(lo, hi) == SF_FREE);
        uint32_t first = fd_cluster_at(lo), last = fd_cluster_at(hi - 1U);
        const uint32_t in[] = {first, last, first + rnd() % (last - first)};
        for (unsigned n = 0; n < 3; n++) {
            fd_fat_set(in[n], n == 2 ? 0xFF7U : 0xFFFFU);  // the end of a file, or a bad cluster
            CHECK(stockfat_range(lo, hi) == SF_USED);
            CHECK(!store() && fd.erases == 0 && fd.progs == 1U);  // the superblock is all that was written
            gws_status(&st);
            CHECK(st.state == GWS_FAILED && !strcmp(st.why, "stock's files lie where the image goes"));
            fd_fat_set(in[n], 0);
        }
        fd_fat_set(first - 1U, 0xFFFFU);  // its neighbours don't matter
        fd_fat_set(last + 1U, 0xFFFFU);
        CHECK(stockfat_range(lo, hi) == SF_FREE && store() && gws_info(&i));
        fd_fat_set(last, 5);  // files came later (stock ran again): refused, and the stored image stays
        CHECK(!store() && gws_info(&i));
        CHECK(quiet());
    }
}

static void test_no_volume(void) {
    struct gws_info i;
    struct gws_status st;
    for (unsigned k = 0; k < 8; k++) {  // a field that can't be: no volume, and old bytes of who knows what
        static const struct {
            uint32_t at, v;
            int n;
        } bad[] = {{510, 0, 2}, {450, 0, 1}, {454, 0x7FF, 4}, {0x3F1FE, 0, 2}, {0x3F00B, 4095, 2}, {0x3F00D, 3, 1}, {0x3F013, 1986, 2},
                   {0x3F036, 0, 3}};
        fresh();
        fd_poke_n(bad[k].at, bad[k].v, bad[k].n);
        CHECK(stockfat_range(DF_GW_BASE, DF_MLOG_BASE) == SF_UNREADABLE);
        CHECK(!store() && fd.erases == 0 && fd.progs == 1U && quiet());
        gws_status(&st);
        CHECK(st.state == GWS_FAILED && !strncmp(st.why, "no FAT volume", 13));
    }
    long steps = 0;
    for (long cut = -1; cut < steps; cut += cut < 40 ? 1 : 1 + (long)(rnd() % 4000U)) {  // no volume, and the place blank
        fresh();
        fd_poke_n(510, 0, 2);
        for (uint32_t a = DF_GW_BASE; a < DF_MLOG_BASE; a += 1U) {
            if (fd_mem[a] != 0xFFU) fd_poke(a, 0xFF);
        }
        unsigned long from = fd.steps;
        fd.tear = (int)(rnd() % 2U);
        fd.budget = cut;
        (void)store();
        if (cut < 0) steps = (long)(fd.steps - from);
        boot();
        CHECK(store() && gws_info(&i) && gws_marked(GWS_AREA, 0) && quiet());  // ours since then, also after a cut
    }
}

static void test_proof(void) {
    struct gwi_status st;
    fresh();
    CHECK(store() && !gws_marked(GWS_PROVEN, stock_crc));
    CHECK(!gwi_start(GWI_FREEHDS));
    bool empty = false, back = false;
    for (gwi_status(&st); st.state == GWI_BUSY && !gws_marked(GWS_PROVEN, stock_crc); gwi_status(&st)) {
        c.now += 1000U;
        ff_poll();
        gwi_poll();
        if (is(FF_GOLDEN, stock, FF_SLOT) && !starts(FF_PRIMARY)) empty = true;
        back = empty && is(FF_PRIMARY, stock, FF_SLOT);
        CHECK(memcmp(mem + FF_SECTOR, ours + FF_SECTOR, 64) != 0);
    }
    CHECK(empty && back && st.state == GWI_BUSY);  // emptied, whole again from golden, marked, and only then ours
    CHECK(run().state == GWI_DONE && is(FF_PRIMARY, ours, LEN));
    boot();
    CHECK(gws_marked(GWS_PROVEN, stock_crc) && !gws_marked(GWS_PROVEN, stock_crc ^ 1U));
    CHECK(store() && gws_marked(GWS_PROVEN, stock_crc));  // a new image doesn't ask for it again
    memcpy(mem, old, FF_SLOT);
    unsigned writes = c.primary_writes;
    CHECK(install(GWI_FREEHDS));
    writes = c.primary_writes - writes;
    fd_poke(DF_GW_MARKS + DF_SECTOR + 9U, 0);  // the mark damaged: in doubt, proven again and marked anew
    unsigned again = c.primary_writes;
    CHECK(install(GWI_FREEHDS) && c.primary_writes - again > 2U * writes && gws_marked(GWS_PROVEN, stock_crc));
    memset(mem + FF_GOLDEN, 0xFF, FF_SLOT);    // golden gone and made anew: proven again, whatever the mark says
    memcpy(mem, stock, FF_SLOT);
    again = c.primary_writes;
    CHECK(install(GWI_FREEHDS) && c.primary_writes - again > 2U * writes && is(FF_PRIMARY, ours, LEN));
    for (unsigned k = 0; k < 2; k++) {         // the proof goes wrong: a program, or a sector gone bad after it
        fresh();
        CHECK(store() && !gwi_start(GWI_FREEHDS));
        bool hit = false;
        for (gwi_status(&st); st.state == GWI_BUSY; gwi_status(&st)) {
            c.now += 1000U;
            ff_poll();
            gwi_poll();
            if (!hit && is(FF_GOLDEN, stock, FF_SLOT) && c.primary_writes > 400U) {
                hit = true;
                if (k) mem[0x1800] ^= 1U;
                else c.corrupt = 1;
            }
        }
        CHECK(hit && st.state == GWI_FAILED && !strcmp(st.msg, "Proof failed, stock still runs") && strlen(st.msg) <= 30U);
        CHECK(is(FF_GOLDEN, stock, FF_SLOT) && !starts(FF_PRIMARY) && !gws_marked(GWS_PROVEN, stock_crc));
        CHECK(install(GWI_FREEHDS) && is(FF_PRIMARY, ours, LEN) && quiet());  // and once more, in full
    }
}

static void test_there_and_back(void) {
    fresh();
    CHECK(gwi_start(GWI_FREEHDS) && c.ops == 0);  // nothing stored
    CHECK(install(GWI_STOCK) && c.ops == 0);      // stock's is in place: nothing to do
    CHECK(store());
    why_not = "Battery low";
    CHECK(gwi_start(GWI_FREEHDS) == why_not && gwi_start(GWI_STOCK) == why_not && c.ops == 0);
    why_not = NULL;
    CHECK(!gwi_start(GWI_FREEHDS) && gwi_start(GWI_STOCK) && run().state == GWI_DONE);
    CHECK(is(FF_GOLDEN, stock, FF_SLOT) && is(FF_PRIMARY, ours, LEN));
    unsigned long ops = c.ops;
    unsigned golden = c.golden_writes;
    CHECK(install(GWI_FREEHDS) && c.ops == ops);  // again: installed already
    memcpy(mem, old, FF_SLOT);                    // an update of ours: golden stays
    CHECK(install(GWI_FREEHDS) && is(FF_PRIMARY, ours, LEN) && c.golden_writes == golden);
    CHECK(install(GWI_STOCK) && is(FF_PRIMARY, stock, FF_SLOT) && c.golden_writes == golden);
    CHECK(quiet());
}

static void test_refusals(void) {
    struct gws_info i;
    fresh();
    info.version = GWI_MAP_VERSION + 1U;
    CHECK(store() && gwi_start(GWI_FREEHDS) && c.ops == 0);
    info.version = GWI_MAP_VERSION;
    CHECK(store());
    mem[0x1000] ^= 1U;                                                // an image we don't know
    CHECK(!gwi_start(GWI_FREEHDS) && run().state == GWI_FAILED && c.ops == 0);
    CHECK(!gwi_start(GWI_STOCK) && run().state == GWI_FAILED && c.ops == 0);
    mem[0x1000] ^= 1U;
    memcpy(mem + FF_GOLDEN, old, FF_SLOT);                            // golden holds something else
    CHECK(!gwi_start(GWI_FREEHDS) && run().state == GWI_FAILED && c.ops == 0);
    c.id = 0xC84017U;                                                 // another chip
    CHECK(gwi_start(GWI_FREEHDS) == NULL && run().state == GWI_FAILED && gwi_start(GWI_STOCK) && c.ops == 0);
    fresh();
    CHECK(store());
    fd_mem[DF_GW_IMAGE + LEN - 1U] ^= 1U;                             // the stored image went bad
    CHECK(!gwi_start(GWI_FREEHDS) && run().state == GWI_FAILED && c.ops == 0 && !gws_info(&i));
    CHECK(store());
    c.corrupt = 400;                                                  // the FPGA's flash takes a wrong bit, in golden, then later
    CHECK(!gwi_start(GWI_FREEHDS) && run().state == GWI_FAILED && is(FF_PRIMARY, stock, FF_SLOT));
    CHECK(quiet());
}

// The data flash changes under the install, after the image was summed: the CRC over what was written sees it
static void test_changed(void) {
    fresh();
    CHECK(store() && !gwi_start(GWI_FREEHDS));
    struct gwi_status st;
    for (gwi_status(&st); st.state == GWI_BUSY && st.permille < 700; gwi_status(&st)) {
        c.now += 1000U;
        ff_poll();
        gwi_poll();
    }
    fd_poke(DF_GW_IMAGE + LEN - 5U, (uint8_t)~fd_mem[DF_GW_IMAGE + LEN - 5U]);
    CHECK(st.state == GWI_BUSY && run().state == GWI_FAILED && !starts(FF_PRIMARY) && is(FF_GOLDEN, stock, FF_SLOT));
    CHECK(install(GWI_STOCK) && is(FF_PRIMARY, stock, FF_SLOT) && quiet());
}

static void test_store_cuts(unsigned step) {
    struct gws_info i;
    fresh();
    CHECK(store());
    long steps = (long)fd.steps;
    for (long cut = 0; cut < steps; cut += 1 + (long)(rnd() % step)) {
        fresh();
        fd.tear = (int)(rnd() % 2U);
        fd.budget = cut;
        bool done = store();
        boot();
        if (gws_info(&i)) {  // only whole, or the header's last bytes were in
            CHECK(memcmp(fd_mem + DF_GW_IMAGE, ours, LEN) == 0);
        } else {
            CHECK(!done);
        }
        if (rnd() % 8U == 0) CHECK(store() && gws_info(&i));
        CHECK(c.ops == 0 && quiet());
    }
    for (long cut = 0; cut < steps; cut += 1 + (long)(rnd() % step)) {  // over an earlier one: gone, or still whole
        fresh();
        CHECK(store());
        fd.budget = cut;
        (void)store();
        boot();
        if (gws_info(&i)) CHECK(memcmp(fd_mem + DF_GW_IMAGE, ours, LEN) == 0);
        CHECK(quiet());
    }
}

// What the FPGA finds at a power-on: golden whole, or a primary that is stock's or ours and whole
static void bootable(void) {
    bool golden = is(FF_GOLDEN, stock, FF_SLOT);
    CHECK(golden || is(FF_PRIMARY, stock, FF_SLOT));
    if (starts(FF_PRIMARY) && !is(FF_PRIMARY, stock, FF_SLOT)) {
        CHECK(golden);
        // Its start with all that follows, or while only the first sector's erase had begun
        CHECK(memcmp(mem + FF_PAGE, ours + FF_PAGE, LEN - FF_PAGE) == 0 ||
              memcmp(mem + FF_SECTOR, stock + FF_SECTOR, FF_SLOT - FF_SECTOR) == 0 ||
              memcmp(mem + FF_SECTOR, old + FF_SECTOR, FF_SLOT - FF_SECTOR) == 0);
    }
}

static void test_install_cuts(unsigned step) {
    static const struct {
        enum gwi_target t;
        const uint8_t *before;
        bool golden, proven;
    } ways[] = {{GWI_FREEHDS, stock, false, false}, {GWI_FREEHDS, old, true, false}, {GWI_FREEHDS, old, true, true},
                {GWI_STOCK, old, true, true}};
    for (unsigned w = 0; w < sizeof ways / sizeof ways[0]; w++) {
        long ops = 1;
        for (long cut = -1; cut < ops; cut += 1 + (cut < 0 ? 0 : (long)(rnd() % step))) {
            fresh();
            CHECK(store());
            memcpy(mem, ways[w].before, FF_SLOT);
            if (ways[w].golden) memcpy(mem + FF_GOLDEN, stock, FF_SLOT);
            if (ways[w].proven) CHECK(gws_mark(GWS_PROVEN, stock_crc));
            c.budget = cut;
            (void)install(ways[w].t);
            if (cut < 0) ops = (long)c.ops;
            bootable();
            boot();
            if (rnd() % 3U == 0) {  // and again in the second try
                c.budget = (long)(rnd() % (unsigned)ops);
                (void)install(ways[w].t);
                bootable();
                boot();
            }
            enum gwi_target then = rnd() % 4U ? ways[w].t : GWI_STOCK;
            CHECK(install(then));
            CHECK(then == GWI_STOCK ? is(FF_PRIMARY, stock, FF_SLOT) : is(FF_PRIMARY, ours, LEN) && is(FF_GOLDEN, stock, FF_SLOT));
            if (then == GWI_FREEHDS) CHECK(gws_marked(GWS_PROVEN, stock_crc));  // never ours without it
            CHECK(quiet());
        }
    }
}

// The power of the data flash goes while the proof is marked: only a whole mark counts, else it is proven again
static void test_mark_cut(void) {
    for (long cut = 0; cut < 17; cut++) {
        fresh();
        CHECK(store());
        fd.budget = cut;
        (void)install(GWI_FREEHDS);  // fails: the stored image reads as zeros
        bootable();
        boot();
        CHECK(!gws_marked(GWS_PROVEN, stock_crc) || cut >= 16);
        CHECK(install(GWI_FREEHDS) && is(FF_PRIMARY, ours, LEN) && gws_marked(GWS_PROVEN, stock_crc));
        CHECK(quiet());
    }
}

// --- the commands ---

static enum gw_running now_running = GW_STOCK;
static enum gw_running fake_running(void) { return now_running; }
static bool fake_power(void) { return true; }
static size_t fake_map(void *dst, size_t cap) { return (void)dst, (void)cap, 0; }
static char text[300];

static bool ask(const char *line) {  // a set command: true when it was taken
    char b[SCPI_LINE_MAX + 1];
    scpi_out_t out = {.buf = text, .cap = sizeof text};
    while (scpi_error_pop()) {
    }
    strcpy(b, line);
    memset(text, 0, sizeof text);
    if (scpi_execute(b, strlen(b), &out)) return strncmp(text, "error", 5) != 0;
    return scpi_error_pop() == 0;
}

static void put_line(char *line, size_t cap, const char *head, uint32_t off, const uint8_t *d, size_t n) {
    static const char set[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int at = snprintf(line, cap, "%s %u,", head, off);
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0U);
        for (size_t k = 0; k < (n - i >= 3 ? 4U : n - i + 1U); k++) line[at++] = set[v >> (18U - 6U * k) & 63U];
    }
    snprintf(line + at, cap - (size_t)at, ",%08X", crc32(0, d, n));
}

static void test_commands(void) {
    static const struct gw_hw hw = {fake_running, fake_power, fake_map, blocked};
    char line[400];
    fresh();
    scpi_init("1", "test");
    gateware_scpi_register(&hw);
    CHECK(ask(":SYST:GATE:STOR?") && !strcmp(text, "none\n"));
    CHECK(ask(":SYST:GATE:INST?") && !strcmp(text, "idle,stock,0,-\n") && !ask(":SYST:GATE:INST FREE") && !ask(":SYST:GATE:INST 1"));
    CHECK(!ask(":SYST:GATE:STOR:BEG 5") && !ask(":SYST:GATE:STOR:PUT?") && !ask(":SYST:GATE:STOR:END"));
    snprintf(line, sizeof line, ":SYST:GATE:STOR:BEG %u,%08X,8D942482,1", LEN, info.crc);
    CHECK(ask(line) && !ask(":SYST:GATE:STOR:PUT?") && store_run().state == GWS_RECEIVING);
    CHECK(!ask(":SYST:GATE:INST FREE"));  // half an image
    for (uint32_t at = 0; at < LEN;) {
        uint32_t n = LEN - at < 160U ? LEN - at : 160U;
        bool silent = rnd() % 2U;
        put_line(line, sizeof line, silent ? ":SYST:GATE:STOR:PUT" : ":SYST:GATE:STOR:PUT?", at, ours + at, n);
        bool bad = rnd() % 9U == 0;
        if (bad) line[40] ^= 1;
        CHECK(strlen(line) <= SCPI_LINE_MAX && ask(line) && (silent || (uint32_t)atol(text) == (bad ? at : at + n)));
        if (!bad) at += n;
    }
    CHECK(ask(":SYST:GATE:STOR:PUT?") && atol(text) == (long)LEN);
    CHECK(ask(":SYST:GATE:STOR:END") && store_run().state == GWS_DONE);
    CHECK(ask(":SYST:GATE:STOR:STAT?") && !strncmp(text, "done,", 5));
    snprintf(line, sizeof line, "%u,%08X,8D942482,1\n", LEN, info.crc);
    CHECK(ask(":SYST:GATE:STOR?") && !strcmp(text, line));
    CHECK(ask(":SYST:GATE:INST FREE") && ask(":SYST:GATE:INST?") && !strcmp(text, "busy,freehds,0,-\n"));
    while (!ff_active()) gwi_poll();
    for (int i = 0; i < 6000; i++) {  // in its jobs and between them nobody else writes
        c.now += 1000U;
        ff_poll();
        snprintf(line, sizeof line, ":SYST:GATE:REST %08X", stock_crc);
        CHECK(!ask(line) && !ask(":SYST:GATE:END") && !ask(":SYST:GATE:CRC 0,1") && !ask(":SYST:GATE:REL PRIM"));
        CHECK(!ask(":SYST:GATE:STOR:BEG 5000,00000000,00000000,1"));
        gwi_poll();
        if (!gwi_active()) break;
    }
    CHECK(run().state == GWI_DONE && is(FF_PRIMARY, ours, LEN) && ask(":SYST:GATE:INST?") && !strncmp(text, "done,freehds,", 13));
    CHECK(!gateware_ask_reload() && gateware_take_reload() == -1);  // stock's can't
    now_running = GW_FREEHDS;
    CHECK(gateware_which() == GW_FREEHDS && gateware_ask_reload() && gateware_take_reload() == 0);
    CHECK(ask(":SYST:GATE:INST STOC") && run().state == GWI_DONE && is(FF_PRIMARY, stock, FF_SLOT) && quiet());
}

// --- by itself (gwauto.c) ---

static const char *unfit_why, *last_said;
static bool is_calm, may, takes = true;        // TAKES: the FPGA starts our image
static bool silent;                            // and then answers nothing
static unsigned said, shown;                   // last words, and notices of the progress
static uint32_t fpga_build;
static const char *unfit(void) { return unfit_why; }
static bool calm(void) { return is_calm; }
static bool may_reload(void) { return may; }
static uint32_t fake_build(void) { return fpga_build; }
static bool fake_dark(void) { return now_running == GW_NONE; }
static uint32_t shown_at, gap;                 // the last notice of the progress, the longest time without one
static const char *last_shown;
static void notice(const char *t, bool last) {
    CHECK(strlen(t) <= 30U && !strchr(t, '\n'));
    if (last) said++, last_said = t;
    else {
        if (shown && now_ms - shown_at > gap) gap = now_ms - shown_at;
        shown++, shown_at = now_ms, last_shown = t;
    }
}
static const struct gwa_hw ahw = {unfit, blocked, calm, may_reload, fake_running, fake_dark, fake_build, notice};

static void start_over(bool power_on) {  // the scope starts; after a power-on or a reload the FPGA has read its flash
    df_init(&fd_bus);
    gwauto_init(&ahw, power_on);
    CHECK(gwauto_held());  // the data flash isn't open yet: the choice isn't known
    boot();
    if (power_on) {
        bool good = takes && is(FF_PRIMARY, ours, LEN);
        now_running = !good ? GW_STOCK : silent ? GW_NONE : GW_FREEHDS;
        fpga_build = good ? info.build : 0;
    }
    unfit_why = NULL;
    is_calm = true;
}

static void pass_ms(uint32_t ms) {  // the main loop, MS long
    for (uint32_t end = now_ms + ms; now_ms != end;) {
        now_ms += 2U;
        fd.now_ns += 2000000U;
        c.now += 2000U;
        gws_poll(now_ms);
        ff_poll();
        if (c.dead) break;  // the power went, the firmware's too
        gwi_poll();
        gwauto_poll(now_ms);
    }
}

static void auto_fresh(void) {
    fresh();
    may = silent = false;
    takes = true;
    said = shown = gap = 0;
    CHECK(store());
    start_over(true);
}
#define LONG 400000U  // longer than any install with its proof

static void test_auto(void) {
    auto_fresh();
    pass_ms(GWA_SETTLE_MS - 100U);
    CHECK(c.ops == 0 && !gwi_active());
    why_not = "Switch the generator off first";  // passes: waited for, not told as a last word
    pass_ms(30000);
    CHECK(c.ops == 0 && said == 0 && !strcmp(gwauto_text(), why_not) && gws_tries(info.crc) == 0);
    why_not = NULL;
    is_calm = false;
    pass_ms(30000);
    CHECK(c.ops == 0 && said == 0 && gws_tries(info.crc) == 0);
    is_calm = true;
    pass_ms(10000);
    CHECK(gwauto_running() && gwi_active());
    pass_ms(LONG);
    CHECK(!gwauto_running() && is(FF_PRIMARY, ours, LEN) && is(FF_GOLDEN, stock, FF_SLOT) && gws_marked(GWS_PROVEN, stock_crc));
    CHECK(shown > 3 && said == 1 && !strcmp(last_said, "Switch off and on to finish") && !gwauto_held());
    unsigned long ops = c.ops;
    start_over(false);  // the firmware alone starts again: the FPGA still runs stock's
    pass_ms(60000);
    CHECK(said == 2 && !strcmp(last_said, "Switch off and on to finish") && c.ops == ops);
    for (int i = 0; i < 3; i++) {
        start_over(true);
        CHECK(now_running == GW_FREEHDS);
        pass_ms(60000);
        CHECK(said == 2 && c.ops == ops && gwauto_text()[0] == 0);
    }
    CHECK(quiet());
}

// Stored while the scope runs, over an older image of ours: installed soon after, loaded when nothing is lost by it
static void test_auto_reload(void) {
    auto_fresh();
    CHECK(gateware_take_reload() == -1);
    memcpy(mem + FF_GOLDEN, stock, FF_SLOT);
    memcpy(mem, old, FF_SLOT);
    now_running = GW_FREEHDS;
    fpga_build = 1;
    CHECK(store());
    pass_ms(GWA_STORE_MS - 100U);
    CHECK(!gwi_active());
    pass_ms(LONG);
    CHECK(is(FF_PRIMARY, ours, LEN) && gateware_take_reload() == -1 && said == 0);
    // the toast (1.5 s) stays up through the install and the wait for the reload (owner)
    CHECK(gap <= 1500U && now_ms - shown_at <= 1500U && !strcmp(last_shown, "FPGA ready: waits for log/save"));
    may = true;
    pass_ms(10);
    CHECK(gateware_take_reload() == 0);
    unsigned was = shown;
    pass_ms(5000);
    CHECK(shown == was);  // loaded: no more
    pass_ms(60000);
    CHECK(gateware_take_reload() == -1);  // once
    start_over(false);                    // it went wrong: an older one still runs. No reload after reload
    pass_ms(60000);
    CHECK(gateware_take_reload() == -1 && said == 1);
    CHECK(quiet());
}

static void test_auto_never(void) {  // lasting refusals: said once, nothing written
    for (int k = 0; k < 3; k++) {
        auto_fresh();
        if (k == 0) unfit_why = "Not for this model";
        if (k == 1) {
            info.version++;
            CHECK(store());
            info.version--;
            start_over(true);
        }
        if (k == 2) mem[0x1000] ^= 1U;  // no stock image we know
        unsigned long ops = c.ops;
        pass_ms(120000);
        CHECK(said == 1 && c.ops == ops && gwauto_text()[0]);
        for (int i = 0; i < 3; i++) {
            start_over(true);
            if (k == 0) unfit_why = "Not for this model";
            pass_ms(120000);
        }
        CHECK(said == 1 && c.ops == ops && gwauto_text()[0] && !gwi_active());
        CHECK(quiet());
    }
    struct gws_info keep = info;  // nothing stored: nothing at all
    fresh();
    said = 0;
    start_over(true);
    pass_ms(60000);
    CHECK(said == 0 && c.ops == 0 && gwauto_text()[0] == 0);
    info = keep;
}

static void test_auto_choice(void) {
#define kept gwauto_held()
    auto_fresh();
    pass_ms(LONG);
    start_over(true);
    CHECK(now_running == GW_FREEHDS && !gwauto_start(GWI_STOCK) && gwauto_held());  // Restore Stock
    pass_ms(LONG);
    CHECK(is(FF_PRIMARY, stock, FF_SLOT) && kept);
    unsigned long ops = c.ops;
    for (int i = 0; i < 2; i++) {
        start_over(true);
        pass_ms(120000);
        CHECK(now_running == GW_STOCK && c.ops == ops && kept);
    }
    CHECK(store());
    pass_ms(120000);
    CHECK(kept && c.ops == ops);  // the same image sent again: no newer one
    ours[LEN - 1U] ^= 1U;
    uint32_t crc = info.crc;
    info.crc = crc32(0, ours, LEN);
    CHECK(store());
    pass_ms(LONG);
    CHECK(!kept && is(FF_PRIMARY, ours, LEN));  // a newer one
    CHECK(!gwauto_start(GWI_STOCK));
    pass_ms(LONG);
    CHECK(kept && !gwauto_start(GWI_FREEHDS));  // Install in the menu
    pass_ms(LONG);
    CHECK(!kept && is(FF_PRIMARY, ours, LEN));
    ours[LEN - 1U] ^= 1U;
    info.crc = crc;
    why_not = "Battery low: connect USB";
    CHECK(gwauto_start(GWI_STOCK) == why_not && !gwauto_held());  // refused: no choice made
    why_not = NULL;
    fd.protect = true;  // the choice can't be kept: stock comes back all the same, and that is said
    CHECK(!gwauto_start(GWI_STOCK) && !strcmp(gwauto_text(), "Stock not kept after power-off"));
    fd.protect = false;
    pass_ms(LONG);
    // What a host writes itself stays: each of the bench's commands
    char line[80];
    for (int k = 0; k < 3; k++) {
        auto_fresh();
        if (k) memcpy(mem + FF_GOLDEN, stock, FF_SLOT);
        snprintf(line, sizeof line, k == 0 ? ":SYST:GATE:KEEP %08X" : k == 1 ? ":SYST:GATE:REST %08X" : ":SYST:GATE:BEG 9000,00000000,%08X",
                 stock_crc);
        CHECK(ask(line) && gwauto_held());
        pass_ms(LONG);
        ops = c.ops;
        start_over(true);
        pass_ms(LONG);
        CHECK(c.ops == ops && kept && !gwi_active() && ask(":SYST:GATE:AUTO?") && !strcmp(text, "0,-\n"));
    }
    CHECK(!ask(":SYST:GATE:AUTO 7") && ask(":SYST:GATE:AUTO ON"));
    pass_ms(LONG);
    CHECK(is(FF_PRIMARY, ours, LEN) && ask(":SYST:GATE:AUTO?") && !strcmp(text, "1,Switch off and on to finish\n"));
    CHECK(ask(":SYST:GATE:AUTO OFF") && gwauto_held() && quiet());
}

#undef kept

#define CHOICE_AT (DF_GW_MARKS + GWS_CHOICE * DF_SECTOR)

// The choice is in the data flash when the command returns, before the FPGA's flash is touched: the power may go at once
static void test_choice_kept(void) {
    char line[80];
    for (int k = 0; k < 5; k++) {
        auto_fresh();
        memcpy(mem + FF_GOLDEN, stock, FF_SLOT);
        memcpy(mem, ours, LEN);
        start_over(true);
        static const char *const cmds[] = {":SYST:GATE:INST STOC", ":SYST:GATE:AUTO OFF", ":SYST:GATE:KEEP %08X", ":SYST:GATE:REST %08X",
                                           ":SYST:GATE:BEG 9000,00000000,%08X"};
        snprintf(line, sizeof line, cmds[k], stock_crc);
        unsigned long erases = fd.erases;
        CHECK(ask(line) && c.ops == 0 && fd.erases == erases);
        start_over(true);
        CHECK(gwauto_held() && ask(":SYST:GATE:AUTO?") && !strncmp(text, "0,", 2));
        memcpy(mem, stock, FF_SLOT);
        start_over(true);
        pass_ms(LONG);
        CHECK(c.ops == 0 && gwauto_held());
        CHECK(ask(":SYST:GATE:AUTO ON") && fd.erases == erases);
        start_over(true);
        CHECK(!gwauto_held());
        pass_ms(LONG);
        CHECK(is(FF_PRIMARY, ours, LEN) && quiet());
    }
    // Over the sector's end and round again, the power cut somewhere in every third
    auto_fresh();
    bool held = false;
    for (unsigned i = 0; i < 700; i++) {
        bool to = !held;
        if (i % 3U == 2U) fd.budget = (long)(fd_rnd() % 24U);
        fd.tear = (int)(i / 3U % 2U);
        bool ok = gwauto_hold(to);
        bool cut = fd.cut;  // then no answer counts
        CHECK(ok || cut);
        start_over(false);
        if (!cut) CHECK(gwauto_held() == to);
        held = gwauto_held();
    }
    CHECK(fd.erase_count[CHOICE_AT / DF_SECTOR] > 0 && quiet());
}

// A mark that can't be read may be a choice: nothing is installed until the user says so
static void test_choice_unreadable(void) {
    for (int k = 0; k < 3; k++) {
        auto_fresh();
        if (k == 1) CHECK(gwauto_hold(true));
        fd_poke(CHOICE_AT + (k == 2 ? DF_SECTOR - 1U : 9U), 0x51);
        start_over(true);
        pass_ms(LONG);
        CHECK(c.ops == 0 && gwauto_held() && said == 0 && !strcmp(gwauto_text(), "Choice unreadable: System menu"));
        ours[LEN - 1U] ^= 1U;  // nor for a newer image
        uint32_t crc = info.crc;
        info.crc = crc32(0, ours, LEN);
        CHECK(store());
        pass_ms(LONG);
        CHECK(c.ops == 0 && gwauto_held());
        CHECK(k == 2 ? ask(":SYST:GATE:AUTO ON") : !gwauto_start(GWI_FREEHDS));
        pass_ms(LONG);
        CHECK(is(FF_PRIMARY, ours, LEN));
        start_over(true);
        CHECK(!gwauto_held() && quiet());
        ours[LEN - 1U] ^= 1U;
        info.crc = crc;
    }
    // A file of stock's where the mark goes, and no image: the restore runs, the file stays
    fresh();
    fd_fat_set(fd_cluster_at(CHOICE_AT), 0xFFFFU);
    fd_poke(CHOICE_AT + 5U, 0x42);
    start_over(true);
    unsigned long steps = fd.steps;
    CHECK(gwauto_hold(true) && gwauto_held() && !gwauto_hold(false) && fd.steps == steps && fd_mem[CHOICE_AT + 5U] == 0x42);
}

static void test_hold_then_auto(void) {  // what the FPGA started with says nothing about an image a host wrote since
    auto_fresh();
    memcpy(mem + FF_GOLDEN, stock, FF_SLOT);
    CHECK(ask(":SYST:GATE:AUTO OFF"));
    memcpy(mem, ours, LEN);
    CHECK(ask(":SYST:GATE:AUTO ON"));
    pass_ms(60000);
    CHECK(said == 1 && !strcmp(last_said, "Switch off and on to finish"));
}

// The image in the primary slot configures the FPGA and answers nothing: stock's goes back by itself
static void dark_fresh(void) {
    auto_fresh();
    pass_ms(LONG);
    CHECK(is(FF_PRIMARY, ours, LEN));
    silent = true;
    said = shown = 0;
    start_over(true);
    CHECK(now_running == GW_NONE);
}

static void dark_over(void) {  // stock's runs: said once, and nothing is installed again without the user
    start_over(true);
    CHECK(now_running == GW_STOCK && gwauto_held() && is(FF_PRIMARY, stock, FF_SLOT) && is(FF_GOLDEN, stock, FF_SLOT));
    unsigned long ops = c.ops;
    for (int i = 0; i < 3; i++) {
        pass_ms(LONG);
        CHECK(said == 1 && !strcmp(last_said, "New FPGA image did not start") && c.ops == ops);
        start_over(true);
    }
    CHECK(ask(":SYST:GATE:AUTO ON"));
    pass_ms(LONG);
    CHECK(c.ops == ops && !strcmp(gwauto_text(), "New FPGA image did not start") && quiet());
}

static void test_dark(void) {
    dark_fresh();
    unsigned long ops = c.ops;
    pass_ms(GWA_SETTLE_MS - 100U);
    CHECK(c.ops == ops && !gwauto_held());
    why_not = "Battery low: connect USB";
    pass_ms(30000);
    CHECK(c.ops == ops && !gwauto_held());
    why_not = NULL;
    pass_ms(LONG);
    CHECK(is(FF_PRIMARY, stock, FF_SLOT) && gwauto_held() && said == 0);
    dark_over();
    silent = false;
    CHECK(!gwauto_start(GWI_FREEHDS));  // the menu may try it again
    pass_ms(LONG);
    start_over(true);
    pass_ms(60000);
    CHECK(now_running == GW_FREEHDS && !gwauto_held() && said == 1 && gwauto_text()[0] == 0);

    for (long cut = 0; cut < 600; cut += 1 + (long)(rnd() % 90U)) {  // the power goes: the next start goes on
        dark_fresh();
        c.budget = cut;
        pass_ms(LONG);
        c.budget = -1;
        bootable();
        bool done = is(FF_PRIMARY, stock, FF_SLOT);
        if (!done) {
            start_over(true);
            pass_ms(LONG);
        }
        CHECK(gwauto_held() && is(FF_GOLDEN, stock, FF_SLOT) && quiet());
    }
}

static void test_not_dark(void) {  // what must not bring stock's image back
    for (int k = 0; k < 5; k++) {
        dark_fresh();
        unsigned long ops = c.ops;
        if (k == 0) pass_ms(GWA_SETTLE_MS + 100U);  // a start slower than any
        if (k == 1) start_over(false);  // the firmware alone started: no power-on
        if (k == 2) {                   // an image for another map
            info.version++;
            CHECK(store());
            info.version--;
            start_over(true);
        }
        if (k == 3) mem[LEN - 1U] ^= 1U;             // not our stored image: the mapping gateware, say
        if (k == 3) CHECK(ask(":SYST:GATE:AUTO OFF"));
        if (k == 3) start_over(true), now_running = GW_NONE;
        for (int i = 0; k == 4 && i < 60; i++) {     // answers now and then
            now_running = i % 5 ? GW_NONE : GW_FREEHDS;
            pass_ms(1000);
        }
        if (k == 4) now_running = GW_FREEHDS;
        if (k == 0) now_running = GW_FREEHDS, fpga_build = info.build;
        pass_ms(LONG);
        CHECK(c.ops == ops && is(FF_GOLDEN, stock, FF_SLOT) && gwauto_held() == (k == 3));
        CHECK(quiet());
    }
}

// A transfer the host gave up ends by itself, and no reload happens in the middle of a job
static void test_silence(void) {
    struct gws_status st;
    fresh();
    start_over(true);
    CHECK(gws_begin(&info));
    for (int i = 0; i < 20; i++) {
        pass_ms(GWS_QUIET_MS - 5000U);
        gws_status(&st);
        CHECK(st.state == GWS_RECEIVING && gws_put(st.next, ours + st.next, 100));
    }
    CHECK(gwi_start(GWI_STOCK));  // meanwhile nothing else can
    pass_ms(GWS_QUIET_MS - 100U);
    CHECK(gws_active());
    pass_ms(200);
    gws_status(&st);
    CHECK(st.state == GWS_FAILED && !strcmp(st.why, "no data for 60 s") && !gws_put(st.next, ours, 10) && !gws_active());
    CHECK(!gwi_start(GWI_STOCK));
    pass_ms(LONG);
    now_running = GW_FREEHDS;
    CHECK(gateware_ask_reload() && !gwi_start(GWI_STOCK) && gateware_take_reload() == -1);
    pass_ms(LONG);
    CHECK(!gwi_active() && gateware_take_reload() == 0 && gateware_take_reload() == -1);
}

// The FPGA doesn't start what was installed: golden runs after the power cycle, and that is the end of it
static void test_auto_guard(void) {
    auto_fresh();
    pass_ms(LONG);
    CHECK(said == 1);
    takes = false;
    unsigned long ops = c.ops;
    for (int i = 0; i < 4; i++) {
        start_over(true);
        pass_ms(120000);
        CHECK(now_running == GW_STOCK && c.ops == ops && said == 2 && !strcmp(gwauto_text(), "FPGA didn't take the new image"));
    }
    CHECK(!strcmp(last_said, gwauto_text()) && quiet());
}

static void test_auto_cuts(unsigned step) {
    auto_fresh();
    pass_ms(LONG);
    long ops = (long)c.ops;
    for (long cut = 0; cut < ops; cut += 1 + (long)(rnd() % step)) {
        auto_fresh();
        bool worn = rnd() % 4U == 0;  // the power goes at every start
        unsigned starts_n = 0;
        for (; starts_n < GWS_TRIES + 3U; starts_n++) {
            c.budget = starts_n == 0 || worn ? (long)(starts_n ? rnd() % 60U : (unsigned)cut) : -1;
            pass_ms(LONG);
            c.budget = -1;
            bootable();
            start_over(true);
            if (now_running == GW_FREEHDS) break;
        }
        if (worn && now_running != GW_FREEHDS) {
            CHECK(gws_tries(info.crc) == GWS_TRIES);
            unsigned long before = c.ops;
            unsigned words = said;
            pass_ms(120000);
            CHECK(c.ops == before && said <= words + 1U && gwauto_text()[0]);  // given up: left to the menu
            CHECK(!gwauto_start(GWI_FREEHDS));
            pass_ms(LONG);
            CHECK(is(FF_PRIMARY, ours, LEN));
        } else {
            CHECK(now_running == GW_FREEHDS);
        }
        CHECK(is(FF_GOLDEN, stock, FF_SLOT) && quiet());
    }
}

// Without an argument everything with fewer cuts; store, install or auto: that one's cuts alone, many
int main(int argc, char **argv) {
    const char *only = argc > 1 ? argv[1] : "";
    for (uint32_t i = 0; i < FF_SLOT; i++) {
        stock[i] = i < 0x20 || i >= 0xB5425U ? 0xFFU : (uint8_t)rnd();
        old[i] = i < 0x20 || i >= 0x9BDBDU ? 0xFFU : (uint8_t)rnd();
        if (i < LEN) ours[i] = i < 0x20 ? 0xFFU : (uint8_t)rnd();
    }
    static const char start[] = "\xCC\x55\xAA\x33\xF0\x00\x00\x06\x00\x01\x4C\x35";
    memcpy(stock + 0x20, start, 12);
    memcpy(old + 0x20, start, 12);
    memcpy(ours + 0x20, start, 12);
    stock_crc = crc32(0, stock, FF_SLOT);
    info = (struct gws_info){LEN, crc32(0, ours, LEN), 0x8D942482U, GWI_MAP_VERSION};
    if (!strcmp(only, "store")) {
        test_store_cuts(300);
    } else if (!strcmp(only, "install")) {
        test_install_cuts(60);
    } else if (!strcmp(only, "auto")) {
        test_auto_cuts(60);
    } else {
        CHECK(!*only);  // a name that fits none would pass for nothing
        test_store();
        test_stock_files();
        test_no_volume();
        test_proof();
        test_there_and_back();
        test_refusals();
        test_changed();
        test_commands();
        test_store_cuts(3000);
        test_mark_cut();
        test_install_cuts(900);
        test_auto();
        test_auto_reload();
        test_auto_never();
        test_auto_choice();
        test_choice_kept();
        test_choice_unreadable();
        test_hold_then_auto();
        test_dark();
        test_not_dark();
        test_silence();
        test_auto_guard();
        test_auto_cuts(500);
    }
    printf(fails ? "gwinstall: %d FAILED\n" : "gwinstall: ok\n", fails);
    return fails != 0;
}
