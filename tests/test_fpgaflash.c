// fpgaflash.c and gateware_scpi.c on a fake GD25Q16 (2 MB): the copy of stock's image, an image sent by a host, the way
// back, every one cut short at any point, and that no write ever leaves its slot.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crc32.h"
#include "deepread.h"
#include "fake_fpgaflash.h"
#include "fpgaflash.h"
#include "gateware_scpi.h"
#include "scpi.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static uint8_t stock[FF_SLOT], ours[FF_SLOT];
static uint32_t stock_crc;
static int8_t buffer[DEEP_LEN];
int8_t *deep_buffer(void) { return buffer; }

static void fresh(void) {  // the scope as it comes: stock's image and nothing else
    memset(mem, 0xFF, sizeof mem);
    memcpy(mem, stock, sizeof stock);
    memset(&c, 0, sizeof c);
    c.id = FF_JEDEC;
    c.budget = -1;
    ff_init(&bus, hold);
}

static void boot(void) {  // power back on
    c.dead = c.wel = c.selected = c.held = false;
    c.busy_until = c.now;
    c.budget = -1;
    ff_init(&bus, hold);
}

static struct ff_status run(void) {
    struct ff_status st;
    for (long i = 0; i < 2000000L; i++) {
        ff_status(&st);
        if (st.state != FF_BUSY) return st;
        c.now += 1000U;
        ff_poll();
    }
    CHECK(!"the job never ended");
    return st;
}

// true: the FPGA would find a valid image there (its start is what it needs first)
static bool is(uint32_t slot, const uint8_t *img, uint32_t len) { return memcmp(mem + slot, img, len) == 0; }
static bool starts(uint32_t slot) { return memcmp(mem + slot + 0x20, "\xCC\x55\xAA\x33", 4) == 0; }

static bool send(const uint8_t *img, uint32_t len) {
    struct ff_status st;
    for (;;) {
        ff_status(&st);
        if (st.state != FF_RECEIVING) return false;
        if (st.done == len) return true;
        uint32_t n = 1U + rnd() % FF_PUT_MAX, end = st.next < FF_HEAD ? FF_HEAD : st.next < FF_SECTOR ? FF_SECTOR : len;
        if (end > len) end = len;
        if (n > end - st.next || st.next < FF_HEAD) n = end - st.next;
        if (!ff_put(st.next, img + st.next, n)) return false;
    }
}

static bool install(const uint8_t *img, uint32_t len) {
    if (!ff_begin(len, crc32(0, img, len), stock_crc)) return false;
    if (run().state != FF_RECEIVING || !send(img, len) || !ff_end()) return false;
    return run().state == FF_DONE;
}

static void test_policy(void) {
    for (int job = FF_NONE; job <= FF_WRITE; job++) {
        for (uint32_t a = 0; a < FF_SIZE; a += FF_SECTOR) {
            bool primary = a < 0xC0000U, golden = a >= 0xD0000U && a < 0x190000U;
            bool want = job == FF_KEEP ? golden : (job == FF_RESTORE || job == FF_WRITE) && primary;
            CHECK(ff_may_write((enum ff_job)job, a, FF_SECTOR) == want);
        }
        CHECK(!ff_may_write((enum ff_job)job, FF_SLOT - 1U, 2));
        CHECK(!ff_may_write((enum ff_job)job, FF_GOLDEN + FF_SLOT - 1U, 2));
        CHECK(!ff_may_write((enum ff_job)job, 0xFFFFFFFFU, 2) && !ff_may_write((enum ff_job)job, 0, 0));
    }
}

static void test_way_there_and_back(void) {
    fresh();
    CHECK(ff_jedec() == FF_JEDEC && !c.held);
    CHECK(!install(ours, 5000) && c.ops == 0);  // no golden image yet: nothing is touched
    CHECK(is(FF_PRIMARY, stock, FF_SLOT));
    CHECK(ff_keep(stock_crc ^ 1U) && run().state == FF_FAILED && c.ops == 0);
    CHECK(ff_keep(stock_crc) && run().state == FF_DONE);
    CHECK(is(FF_GOLDEN, stock, FF_SLOT) && is(FF_PRIMARY, stock, FF_SLOT) && c.primary_writes == 0 && !c.held);
    unsigned long ops = c.ops;
    CHECK(ff_keep(stock_crc) && run().state == FF_DONE && c.ops == ops);  // again: nothing to do
    CHECK(install(stock, FF_SLOT) && is(FF_PRIMARY, stock, FF_SLOT));     // the proof AGENTS.md asks for
    unsigned long primary = c.primary_writes;
    CHECK(ff_restore(stock_crc) && run().state == FF_DONE && c.primary_writes == primary);  // equal already: nothing to do
    CHECK(ff_prove(stock_crc) && !ff_prove(stock_crc) && run().state == FF_DONE && is(FF_PRIMARY, stock, FF_SLOT));
    CHECK(c.primary_writes > primary + FF_SLOT / FF_SECTOR / 2U);                           // but a proof writes all of it
    CHECK(ff_restore(stock_crc) && run().state == FF_DONE);                                 // and only itself
    CHECK(!ff_prove(stock_crc ^ 1U) || run().state == FF_FAILED);
    unsigned golden = c.golden_writes;
    static const uint32_t lens[] = {1, FF_HEAD - 1, FF_HEAD, FF_HEAD + 1, 200, FF_SECTOR - 1, FF_SECTOR, FF_SECTOR + 1, 626777, FF_SLOT};
    for (unsigned i = 0; i < sizeof lens / sizeof lens[0]; i++) {
        CHECK(install(ours, lens[i]));
        CHECK(is(FF_PRIMARY, ours, lens[i]));
        for (uint32_t a = lens[i]; a < FF_SLOT; a++) {
            if (mem[a] != 0xFF) {
                CHECK(!"something left after the image");
                break;
            }
        }
    }
    CHECK(!ff_put(0, ours, 1) && !ff_end());
    CHECK(ff_keep(crc32(0, ours, FF_SLOT)) && run().state == FF_FAILED);  // ours never becomes the golden one
    CHECK(c.golden_writes == golden && is(FF_GOLDEN, stock, FF_SLOT));
    CHECK(ff_restore(stock_crc ^ 1U) && run().state == FF_FAILED && is(FF_PRIMARY, ours, FF_SLOT));
    CHECK(ff_restore(stock_crc) && run().state == FF_DONE && is(FF_PRIMARY, stock, FF_SLOT));
    mem[0x5000] ^= 0x0FU;                                                 // one copy straight after another
    CHECK(ff_restore(stock_crc) && run().state == FF_DONE && is(FF_PRIMARY, stock, FF_SLOT));
    mem[0x5000] ^= 0x0FU;
    CHECK(ff_restore(stock_crc));
    struct ff_status st;
    for (ff_status(&st); st.state == FF_BUSY && st.done < 2U * FF_SLOT + 0x20000U; ff_status(&st)) {
        c.now += 1000U;
        ff_poll();
    }
    mem[0x1234] ^= 1U;                                                    // a copied sector goes bad: the last look sees it
    CHECK(st.state == FF_BUSY && run().state == FF_FAILED && !starts(FF_PRIMARY));  // and leaves the FPGA to golden
    CHECK(ff_restore(stock_crc) && run().state == FF_DONE && is(FF_PRIMARY, stock, FF_SLOT));
    CHECK(ff_begin(9000, crc32(0, ours, 9000), stock_crc) && run().state == FF_RECEIVING && send(ours, 9000));
    ff_status(&st);
    CHECK(!ff_put(st.next, ours + st.next, 10) && ff_end() && run().state == FF_DONE);  // nothing after the last byte
    CHECK(ff_restore(stock_crc) && run().state == FF_DONE);
    CHECK(c.outside == 0 && c.wrong == 0 && !c.held);
    CHECK(ff_crc(FF_GOLDEN, FF_SLOT) && !ff_crc(0, 1) && run().crc == stock_crc);
    CHECK(!ff_crc(0, FF_SIZE + 1U) && !ff_crc(FF_SIZE, 1) && !ff_crc(0, 0));
}

// What golden may hold when a host asks for a write, a restore or the copy
static void test_golden(void) {
    static uint8_t empty[FF_SLOT];
    memset(empty, 0xFF, sizeof empty);
    uint32_t none = crc32(0, empty, FF_SLOT);
    fresh();
    CHECK(ff_begin(9000, 0, none) && run().state == FF_FAILED && c.ops == 0);   // its CRC is right, but it is no image
    CHECK(ff_restore(none) && run().state == FF_FAILED && c.ops == 0 && is(FF_PRIMARY, stock, FF_SLOT));
    memset(mem, 0xFF, FF_SLOT);
    CHECK(ff_keep(none) && run().state == FF_FAILED && c.ops == 0);
    for (unsigned at = 0; at < 2; at++) {                                       // another image, its first sector the same
        fresh();
        memcpy(mem + FF_GOLDEN, stock, FF_SLOT);
        mem[FF_GOLDEN + (at ? FF_SLOT - 1U : FF_SECTOR)] = 0;
        mem[FF_GOLDEN + 0x7000U] = (uint8_t)~stock[0x7000];
        CHECK(ff_keep(stock_crc) && run().state == FF_FAILED && c.ops == 0);
    }
    fresh();
    memcpy(mem + FF_GOLDEN + FF_SECTOR, ours, 20000);                           // remains without a start
    CHECK(ff_keep(stock_crc) && run().state == FF_DONE && is(FF_GOLDEN, stock, FF_SLOT));
    boot();
    uint32_t t = c.now;
    c.busy_until = c.now + 200000U;                                             // an erase from before still runs
    CHECK(!ff_restore(stock_crc) && !ff_crc(0, 1) && c.now - t < 100U && !c.held && c.wrong == 0);
    c.now += 300000U;
    CHECK(ff_restore(stock_crc) && run().state == FF_DONE);
    CHECK(ff_begin(9000, crc32(0, ours, 9000), stock_crc) && run().state == FF_RECEIVING);
    for (uint32_t i = FF_SECTOR; i < 9000U; i += 100U) CHECK(ff_put(i, ours + i, 9000U - i < 100U ? 9000U - i : 100U));
    for (uint32_t i = FF_HEAD; i < FF_SECTOR; i += FF_HEAD) CHECK(ff_put(i, ours + i, FF_HEAD));
    CHECK(!starts(FF_PRIMARY) && !ff_put(0, ours, FF_HEAD - 1U) && !ff_end());  // its start only whole
    CHECK(ff_put(0, ours, FF_HEAD) && ff_end() && run().state == FF_DONE);
    CHECK(c.outside == 0 && c.wrong == 0);
}

static void test_bad_images(void) {
    fresh();
    CHECK(ff_keep(stock_crc) && run().state == FF_DONE);
    CHECK(!ff_begin(0, 0, stock_crc) && !ff_begin(FF_SLOT + 1U, 0, stock_crc));
    CHECK(ff_begin(9000, 0x12345678U, stock_crc) && run().state == FF_RECEIVING);
    CHECK(!starts(FF_PRIMARY));
    CHECK(!ff_put(0, ours, 10) && !ff_put(FF_SECTOR + 1U, ours, 10) && !ff_end());  // out of order, not complete
    CHECK(!ff_put(FF_SECTOR, ours, 0) && !ff_put(FF_SECTOR, ours, FF_PUT_MAX + 1U));
    CHECK(send(ours, 9000) && ff_end() && run().state == FF_FAILED && !starts(FF_PRIMARY));  // a wrong CRC leaves no image
    CHECK(ff_begin(9000, crc32(0, ours, 9000), stock_crc) && run().state == FF_RECEIVING);
    c.corrupt = 20;
    CHECK(!send(ours, 9000) && !starts(FF_PRIMARY) && !c.held);
    c.protect = true;                                                     // a chip that takes nothing
    CHECK(ff_restore(stock_crc) && run().state == FF_FAILED);
    c.protect = false;
    CHECK(ff_restore(stock_crc) && run().state == FF_DONE && is(FF_PRIMARY, stock, FF_SLOT));
    mem[FF_GOLDEN + 0x500] ^= 1U;                                         // golden damaged: the primary is left alone
    CHECK(ff_begin(9000, 0, stock_crc) && run().state == FF_FAILED && is(FF_PRIMARY, stock, FF_SLOT));
    c.id = 0xC84017U;
    CHECK(!ff_keep(stock_crc) && !ff_begin(1, 0, 0) && !ff_restore(0) && !ff_crc(0, 1) && !c.held);
    uint8_t b[4];
    CHECK(!ff_read(0, b, 4) && ff_jedec() == 0xC84017U);
    CHECK(c.outside == 0 && c.wrong == 0);
}

// The power goes at any moment: at least one valid image, or a primary without its start, and the same job ends well later
static void test_cuts(unsigned step) {
    fresh();
    CHECK(ff_keep(stock_crc) && run().state == FF_DONE);
    long keep_ops = (long)c.ops;
    c.ops = 0;
    CHECK(install(ours, 60000));
    long write_ops = (long)c.ops;
    c.ops = 0;
    CHECK(ff_restore(stock_crc) && run().state == FF_DONE);
    long restore_ops = (long)c.ops;
    for (long cut = 0; cut < keep_ops; cut += 1 + (long)(rnd() % step)) {
        fresh();
        c.budget = cut;
        CHECK(ff_keep(stock_crc));
        run();
        CHECK(is(FF_PRIMARY, stock, FF_SLOT));
        boot();
        if (rnd() % 2U) {                                                 // and again in the second try
            c.budget = (long)(rnd() % (unsigned)keep_ops);
            CHECK(ff_keep(stock_crc));
            run();
            boot();
        }
        CHECK(ff_keep(stock_crc) && run().state == FF_DONE && is(FF_GOLDEN, stock, FF_SLOT));
    }
    for (int way = 0; way < 2; way++) {
        for (long cut = 0; cut < (way ? restore_ops : write_ops); cut += 1 + (long)(rnd() % step)) {
            memcpy(mem, way ? ours : stock, FF_SLOT);
            memcpy(mem + FF_GOLDEN, stock, FF_SLOT);
            boot();
            c.budget = cut;
            if (way) {
                CHECK(ff_restore(stock_crc));
                run();
            } else {
                install(ours, 60000);
            }
            CHECK(is(FF_GOLDEN, stock, FF_SLOT));
            // Its start is there only with all that follows its last command, or while only the first sector's erase had begun
            const uint8_t *now = way ? stock : ours;
            uint32_t len = way ? FF_SLOT : 60000U;
            if (starts(FF_PRIMARY)) {
                CHECK(memcmp(mem + FF_PAGE, now + FF_PAGE, len - FF_PAGE) == 0 ||
                      memcmp(mem + FF_SECTOR, (way ? ours : stock) + FF_SECTOR, FF_SLOT - FF_SECTOR) == 0);
            }
            boot();
            CHECK(ff_restore(stock_crc) && run().state == FF_DONE && is(FF_PRIMARY, stock, FF_SLOT));
        }
    }
    CHECK(c.outside == 0 && c.wrong == 0);
}

// --- the commands ---

static enum gw_running now_running;
static bool power_good;
static enum gw_running fake_running(void) { return now_running; }
static bool fake_power(void) { return power_good; }
static const char *fake_blocked(void) { return power_good ? NULL : "Battery low"; }
static size_t fake_map(void *dst, size_t cap) {
    memset(dst, 0x5A, 100);
    return cap >= 100 ? 100 : 0;
}

static char text[512];
static const uint8_t *block;  // the reply's, wherever it was put
static size_t block_len;
static bool ask(const char *line) {  // a set command: true when it was taken
    char b[SCPI_LINE_MAX + 1];
    scpi_out_t out = {.buf = text, .cap = sizeof text};
    while (scpi_error_pop()) {
    }
    CHECK(strlen(line) <= SCPI_LINE_MAX);
    strcpy(b, line);
    memset(text, 0, sizeof text);
    bool replied = scpi_execute(b, strlen(b), &out);
    if (text[0] == '#') {
        size_t digits = (size_t)(text[1] - '0');
        block_len = strtoul(text + 2, NULL, 10) % 100000U;
        if (!out.ext) {
            char n[8] = {0};
            memcpy(n, text + 2, digits);
            block_len = strtoul(n, NULL, 10);
        }
        block = out.ext ? out.ext : (uint8_t *)text + 2 + digits;
        CHECK(!out.ext || out.ext_len == block_len);
    }
    if (replied) return strncmp(text, "error", 5) != 0;
    return scpi_error_pop() == 0;
}

static void put_line(char *line, size_t cap, uint32_t off, const uint8_t *d, size_t n, uint32_t crc) {
    static const char set[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int at = snprintf(line, cap, ":SYST:GATE:PUT? %u,", off);
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0U);
        for (size_t k = 0; k < (n - i >= 3 ? 4U : n - i + 1U); k++) line[at++] = set[v >> (18U - 6U * k) & 63U];
    }
    snprintf(line + at, cap - (size_t)at, ",%08X", crc);
}

// Into the loader in the middle of a job: the pins are the FPGA's again, and the next start goes on
static void test_leave(void) {
    fresh();
    CHECK(ff_keep(stock_crc) && c.held);
    for (int i = 0; i < 2000; i++) c.now += 1000U, ff_poll();
    CHECK(ff_active() && c.held);
    ff_leave();
    struct ff_status st;
    ff_status(&st);
    CHECK(!c.held && !c.selected && st.state == FF_FAILED && c.outside == 0 && c.wrong == 0);
    c.now += 1000000U;
    CHECK(ff_keep(stock_crc) && run().state == FF_DONE && is(FF_GOLDEN, stock, FF_SLOT));
    ff_leave();  // nothing runs: the job's result stays
    ff_status(&st);
    CHECK(st.state == FF_DONE);
}

static void test_commands(void) {
    static const struct gw_hw hw = {fake_running, fake_power, fake_map, fake_blocked};
    char line[400];
    fresh();
    scpi_init("1", "test");
    gateware_scpi_register(&hw);
    now_running = GW_STOCK;
    power_good = true;
    CHECK(ask(":SYST:GATE:INFO?") && !strcmp(text, "C84015,stock,0,851968,786432,192\n"));
    CHECK(ask(":SYST:GATE:STAT?") && !strcmp(text, "idle,none,0,0,00000000,0,-\n"));
    CHECK(ask(":SYSTem:GATEware:READ? 32,4") && block_len == 4 && !memcmp(block, "\xCC\x55\xAA\x33", 4));
    CHECK(!ask(":SYST:GATE:READ? 0,2049") && !ask(":SYST:GATE:READ? 2097152,1") && !ask(":SYST:GATE:READ? 0"));
    CHECK(!ask(":SYST:GATE:MAP?") && !ask(":SYST:GATE:REL PRIM") && gateware_take_reload() == -1);  // stock runs
    CHECK(!ask(":SYST:GATE:KEEP") && !ask(":SYST:GATE:KEEP 123") && !ask(":SYST:GATE:KEEP 1234567X"));
    snprintf(line, sizeof line, ":SYST:GATE:KEEP %08X", stock_crc);
    power_good = false;
    CHECK(!ask(line) && c.ops == 0);
    power_good = true;
    CHECK(ask(line) && !ask(line) && !ask(":SYST:GATE:READ? 0,1"));  // one job at a time
    CHECK(ask(":SYST:GATE:STAT?") && !strncmp(text, "busy,keep,", 10));
    CHECK(run().state == FF_DONE && ask(":SYST:GATE:STAT?") && !strncmp(text, "done,keep,", 10));
    snprintf(line, sizeof line, ":SYST:GATE:BEG 5000,%08X,%08X", crc32(0, ours, 5000), stock_crc);
    CHECK(!ask(":SYST:GATE:PUT? 0,AAAA,00000000") && ask(line) && run().state == FF_RECEIVING);
    now_running = GW_NONE;
    CHECK(!ask(":SYST:GATE:MAP?") && !ask(":SYST:GATE:REL GOLD"));   // not with half an image
    put_line(line, sizeof line, 4096, ours + 4096, 160, crc32(0, ours + 4096, 160) ^ 1U);
    CHECK(strlen(line) <= SCPI_LINE_MAX && ask(line) && !strcmp(text, "4096\n"));  // damaged: the same offset again
    for (uint32_t off = 4096, done = 0; done < 5000;) {
        uint32_t end = off < 128 ? 128 : off < 4096 ? 4096 : 5000, n = end - off < 160 ? end - off : 160;
        put_line(line, sizeof line, off, ours + off, n, crc32(0, ours + off, n));
        CHECK(ask(line));
        if (rnd() % 4U == 0) CHECK(ask(line) && atol(text) == (long)(off < 128 ? 5000U : off + n < end ? off + n : off < 4096 ? 0U : 128U));  // the reply was lost: sent twice
        done += n;
        off = (uint32_t)atol(text);
    }
    CHECK(ask(":SYST:GATE:END") && run().state == FF_DONE && is(FF_PRIMARY, ours, 5000));
    CHECK(ask(":SYST:GATE:MAP?") && block_len == 100);
    CHECK(ask(":SYST:GATE:REL PRIM") && gateware_take_reload() == 0 && gateware_take_reload() == -1);
    now_running = GW_FREEHDS;
    CHECK(ask(":SYST:GATE:REL GOLD") && gateware_take_reload() == 0x0D && !ask(":SYST:GATE:REL 5") && !ask(":SYST:GATE:MAP?"));
    CHECK(ask(":SYST:GATE:CRC 0,5000") && run().crc == crc32(0, ours, 5000));
    snprintf(line, sizeof line, ":SYST:GATE:REST %08X", stock_crc);
    CHECK(ask(line) && run().state == FF_DONE && is(FF_PRIMARY, stock, FF_SLOT));
    CHECK(c.outside == 0 && c.wrong == 0);
}

int main(int argc, char **argv) {
    bool full = argc > 1 && !strcmp(argv[1], "full");
    for (uint32_t i = 0; i < FF_SLOT; i++) {
        stock[i] = i < 0x20 || i >= 0xB5425U ? 0xFFU : (uint8_t)rnd();
        ours[i] = i < 0x20 ? 0xFFU : (uint8_t)rnd();
    }
    memcpy(stock + 0x20, "\xCC\x55\xAA\x33\xF0\x00\x00\x06\x00\x01\x4C\x35", 12);
    memcpy(ours + 0x20, "\xCC\x55\xAA\x33\xF0\x00\x00\x06\x00\x01\x4C\x35", 12);
    stock_crc = crc32(0, stock, FF_SLOT);
    test_policy();
    test_way_there_and_back();
    test_golden();
    test_bad_images();
    test_leave();
    test_commands();
    test_cuts(full ? 60 : 400);
    printf(fails ? "fpgaflash: %d FAILED\n" : "fpgaflash: ok\n", fails);
    return fails != 0;
}
