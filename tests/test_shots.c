// shots.c (the Save key's screenshots in the data flash) and shots_scpi.c on the fake chip: a save in small polled steps
// that holds the frame and never waits for an erase, the ring of 21 slots keeping the newest 20, a power cut at many
// points (the slot is invalid, the others intact), blank-slot erase ahead, a reader's guard, Clear, and the SCPI replies.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FD_BYTE_NS 267  // 30 MHz, as spi_hw.h
#include "crc32.h"
#include "dataflash.h"
#include "deepread.h"
#include "fake_dataflash.h"
#include "png_enc.h"
#include "scpi.h"
#include "scrpng.h"
#include "shots.h"
#include "shots_scpi.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

// The fake screen the read-back returns: RGB565 made of the 16 colours the firmware knows (black, white, C0-CC, CD), a block
// (6 rows) at a time as the FPGA gives it
static uint16_t pal13[13];
static const uint16_t PAL_CD = 0x9CD3;
static uint16_t pal_cd(void) { return PAL_CD; }
static uint16_t pal16[16];
static uint16_t scr[PNG_H * PNG_W];
static int fail_block = -1;  // a block whose trigger fails
static bool hw_on;
static unsigned hw_blk, hw_rd, hw_begins;
static uint8_t rbuf[8000];  // the record buffer
int8_t *deep_buffer(void) { return (int8_t *)rbuf; }  // shots_scpi.c builds its replies in it

static void fh_begin(void) {
    hw_on = true;
    hw_begins++;
}
static bool fh_trigger(unsigned b) {
    if ((int)b == fail_block) return false;
    hw_blk = b;
    hw_rd = 0;
    return true;
}
static void fh_pixels(uint16_t *px, unsigned n) {
    memcpy(px, &scr[hw_blk * 1920U + hw_rd], n * 2U);
    hw_rd += n;
}
static void fh_end(void) { hw_on = false; }
static const struct scrpng_hw fake_hw = {fh_begin, fh_trigger, fh_pixels, fh_end};

// A screen that depends on SEED: bars, blocks, a line, some noise rows
static void make_screen(unsigned seed) {
    pal16[0] = 0x0000;
    pal16[1] = 0xFFFF;
    for (unsigned i = 0; i < 13; i++) pal16[2 + i] = pal13[i];
    pal16[15] = PAL_CD;
    unsigned st = seed * 2654435761U + 1U;
    for (unsigned y = 0; y < PNG_H; y++) {
        for (unsigned x = 0; x < PNG_W; x++) {
            unsigned c = (y < 19 || y > 220) ? 2U + seed % 5U : (x / 40U + y / 25U + seed) % 3U ? 0U : 9U;
            if (y == 100 + seed % 30U) c = 4;
            if (y >= 30 && y < 36) {
                st = st * 1103515245U + 12345U;
                c = (st >> 16) & 15U;
            }
            if (seed >= 200U) {  // noise everywhere: the largest file
                st = st * 1103515245U + 12345U;
                c = (st >> 16) & 15U;
            }
            scr[y * PNG_W + x] = pal16[c];
        }
    }
}

static unsigned idx_of(uint16_t p) {
    for (unsigned i = 0; i < 16; i++) {
        if (pal16[i] == p) return i;
    }
    return 99;  // off the palette: the tests that use it do not compare bytes
}

// The PNG the encoder makes of the screen, on its own: what a slot and the live query must hold
static size_t expect_png(unsigned seed, uint8_t *out) {
    make_screen(seed);
    struct png_enc e;
    png_init(&e, pal16);
    size_t n = 0;
    static uint8_t rows[6 * PNG_ROW_BYTES];
    for (unsigned b = 0; b < 40; b++) {
        for (unsigned i = 0; i < 1920; i += 2) rows[i / 2] = (uint8_t)(idx_of(scr[b * 1920U + i]) << 4 | idx_of(scr[b * 1920U + i + 1U]));
        n += png_rows(&e, rows, 6, out + n);
    }
    return n;
}

static uint32_t ms_now(void) { return (uint32_t)(fd.now_ns / 1000000U); }

// One main-loop pass: about a millisecond of other work, then the poll
static void pass(void) {
    fd.now_ns += 1000000U;
    shots_poll(ms_now());
}

static unsigned run_idle(unsigned max) {
    unsigned n = 0;
    while (shots_active() && n < max && !fd.cut) {
        pass();
        n++;
    }
    return n;
}

static void boot(void) {
    for (unsigned i = 0; i < 13; i++) pal13[i] = (uint16_t)(0x1111U * (i + 1U));
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
    shots_init(&fake_hw, rbuf, pal13, pal_cd);
}

static void fresh(void) {
    fd_reset();
    fd.prog_us = 700;
    fd.erase_us = 25000;  // 15-31 ms measured
    fail_block = -1;
    hw_on = false;
    hw_begins = 0;
    boot();
    run_idle(10000);
}

// A save as the main loop sees it: held until shots_busy() is false. Returns the passes it held for.
static unsigned save(unsigned seed, const char *screen) {
    make_screen(seed);
    if (!shots_request(screen, ms_now())) return 0;
    CHECK(shots_busy());
    unsigned n = 0;
    while (shots_busy() && n < 100000 && !fd.cut) {
        pass();
        n++;
    }
    return n;
}

static uint8_t want_png[PNG_FILE_MAX + 2048], got_png[PNG_FILE_MAX + 2048];

// Shot N must be a PNG of the screen made by SEED, byte for byte, with the right header data
static bool stream_is(unsigned n, unsigned seed, const char *screen) {
    size_t wn = expect_png(seed, want_png);
    struct shot_info i;
    if (!shots_info(n, &i) || i.bytes != wn || strcmp(i.screen, screen) != 0) return false;
    if (!shots_stream_begin(n) || shots_stream_len() != wn) return false;
    bool ok = shots_read(0, got_png, wn) && memcmp(got_png, want_png, wn) == 0;
    uint8_t part[100];  // a read in the middle
    ok = ok && shots_read(wn / 2U, part, sizeof part) && memcmp(part, want_png + wn / 2U, sizeof part) == 0;
    ok = ok && !shots_read(wn, got_png, 1) && !shots_read(1, got_png, wn);
    shots_stream_end();
    return ok && memcmp(got_png, "\x89PNG\r\n\x1a\n", 8) == 0;
}

static char msg[32];
static bool take(void) { return shots_take_message(msg, sizeof msg); }

static void basics(void) {
    fresh();
    CHECK(shots_count() == 0 && !shots_busy() && !shots_active() && !hw_on);
    char st[SHOTS_STATUS_MIN];
    shots_status(st, sizeof st);
    CHECK(strstr(st, "state=idle") && strstr(st, "count=0") && strstr(st, "ready=1"));
    unsigned held = save(1, "OSC");
    CHECK(held > 0 && !shots_busy() && !hw_on && hw_begins == 1);
    CHECK(take() && strcmp(msg, "Saved 1/20") == 0 && !take());
    CHECK(shots_count() == 1 && shots_verify(1));
    struct shot_info i;
    CHECK(shots_info(1, &i) && i.seq == 1 && strcmp(i.screen, "OSC") == 0 && i.ms > 0 && i.bytes > 1000 && i.bytes < PNG_FILE_MAX);
    CHECK(stream_is(1, 1, "OSC"));
    // the read-back settles 100 ms, then a block a pass (40), the file written two pages a pass: the screen is held for that
    printf("  one save held the screen for %u passes of 1 ms plus the writes, the PNG is %u bytes\n", held, (unsigned)i.bytes);
    CHECK(held >= 140 && held <= 260);
    shots_status(st, sizeof st);
    printf("  %s\n", st);
    CHECK(strstr(st, "last=ok") && strstr(st, "saves=1") && strstr(st, "inexact=0"));
    CHECK(fd_clean_shots() && fd.violations == 0);
    CHECK(fd.erases == 0);  // a blank chip needs no erase at all
    save(2, "DMM");
    save(3, "AG");
    CHECK(take() && strcmp(msg, "Saved 3/20") == 0);
    CHECK(shots_count() == 3 && stream_is(2, 2, "DMM") && stream_is(3, 3, "AG") && stream_is(1, 1, "OSC"));
}

// Pixels that are not one of the 16 colours: the nearest is used and counted, the file is still a whole PNG
static void inexact(void) {
    fresh();
    make_screen(4);
    scr[100 * PNG_W + 100] = 0x0821;  // nearly black
    scr[100 * PNG_W + 101] = 0xFFDF;  // nearly white
    scr[200 * PNG_W + 5] = 0x1234;
    CHECK(shots_request("OSC", ms_now()));
    while (shots_busy()) pass();
    take();
    char st[SHOTS_STATUS_MIN];
    shots_status(st, sizeof st);
    CHECK(strstr(st, "inexact=3") && strstr(st, "last=ok"));
    CHECK(shots_verify(1));
    // a block the FPGA does not answer: no shot, the read-back ended, the slot not valid
    fail_block = 7;
    make_screen(5);
    CHECK(shots_request("OSC", ms_now()));
    while (shots_busy()) pass();
    CHECK(take() && strcmp(msg, "Save failed") == 0 && !hw_on && shots_count() == 1);
    fail_block = -1;
    save(6, "OSC");
    CHECK(take() && shots_count() == 2 && stream_is(2, 6, "OSC"));
}

// No poll waits for an erase: the longest is two page programs and their read-back (the read-back itself is not timed here)
static void no_stall(void) {
    fresh();
    for (unsigned k = 0; k < 25; k++) save(k + 10U, "OSC");
    char st[SHOTS_STATUS_MIN];
    shots_status(st, sizeof st);
    const char *p = strstr(st, "max_poll_us=");
    unsigned long us = p ? strtoul(p + 12, NULL, 10) : 0xFFFFFFUL;
    printf("  25 saves, %lu erases: longest poll %lu us\n", fd.erases, us);
    CHECK(us < 3500);  // an erase waited out would be 25 ms and up
    CHECK(fd.violations == 0 && fd_clean_shots());
    CHECK(fd.erases > 0);
}

static void ring(void) {
    fresh();
    for (unsigned k = 1; k <= 45; k++) {
        save(k, "OSC");
        CHECK(take());
        unsigned want = k < SHOT_KEEP ? k : SHOT_KEEP;
        CHECK(shots_count() == want);
    }
    CHECK(shots_count() == 20);
    for (unsigned n = 1; n <= 20; n++) {
        struct shot_info i;
        CHECK(shots_info(n, &i) && i.seq == 25U + n);  // 26..45: the newest twenty, oldest first
        CHECK(stream_is(n, 25U + n, "OSC"));
    }
    CHECK(!shots_info(21, &(struct shot_info){0}) && !shots_info(0, &(struct shot_info){0}));
    // 21 slots, 20 readable: the one after the newest is blank, erased ahead
    run_idle(10000);
    unsigned blank = 0;
    for (unsigned s = 0; s < DF_SHOT_SLOTS; s++) {
        bool b = true;
        for (uint32_t a = 0; a < DF_SHOT_SLOT_BYTES; a++) b = b && fd_mem[DF_SHOT_BASE + s * DF_SHOT_SLOT_BYTES + a] == 0xFF;
        blank += b;
    }
    CHECK(blank == 1);
    CHECK(fd_clean_shots() && fd.violations == 0);
    CHECK(fd.erase_count[DF_SUPER_BASE / DF_SECTOR] == 0 && fd.erase_count[DF_TEST_BASE / DF_SECTOR] == 0);
    for (uint32_t s = DF_RING_BASE / DF_SECTOR; s < DF_RING_END / DF_SECTOR; s++) CHECK(fd.erase_count[s] == 0);
    for (uint32_t s = DF_SHOT_END / DF_SECTOR; s < DF_SIZE / DF_SECTOR; s++) CHECK(fd.erase_count[s] == 0);
    unsigned worst = 0;
    for (uint32_t s = DF_SHOT_BASE / DF_SECTOR; s < DF_SHOT_END / DF_SECTOR; s++) {
        if (fd.erase_count[s] > worst) worst = fd.erase_count[s];
    }
    CHECK(worst <= 3);
    // a reboot reads the ring back as it was
    fd_power_cycle();
    boot();
    run_idle(10000);
    CHECK(shots_count() == 20 && stream_is(20, 45, "OSC") && stream_is(1, 26, "OSC"));
    save(46, "OSC");
    CHECK(shots_count() == 20 && stream_is(20, 46, "OSC") && stream_is(1, 27, "OSC"));
}

static void refusals(void) {
    fd_reset();
    df_init(&fd_bus);
    fd.id[0] = 0x11;  // another chip: never opened for writing
    CHECK(df_open() == DF_WRONG_ID);
    shots_init(&fake_hw, rbuf, pal13, pal_cd);
    CHECK(!shots_request("OSC", 0) && take() && strcmp(msg, "No data flash") == 0);
    CHECK(shots_count() == 0 && !shots_clear() && fd.progs == 0 && fd.erases == 0);
    char st[SHOTS_STATUS_MIN];
    shots_status(st, sizeof st);
    CHECK(strstr(st, "state=nochip"));

    fresh();
    CHECK(shots_request("OSC", ms_now()));
    CHECK(!shots_request("OSC", ms_now()) && take() && strcmp(msg, "Busy, try again") == 0);  // a second tap while one is held
    CHECK(!shots_clear());
    while (shots_busy()) pass();
    take();
    // a reader holds off a Clear, and is dropped when it goes away
    CHECK(shots_stream_begin(1));
    CHECK(!shots_clear());
    for (unsigned i = 0; i < 61; i++) {
        fd.now_ns += 1000000000U;
        shots_poll(ms_now());
    }
    CHECK(shots_clear());  // 60 s without a read: the reader was dropped
    run_idle(100000);
    save(1, "OSC");
    save(2, "OSC");
    take();
    CHECK(!shots_stream_begin(0) && !shots_stream_begin(99));
    // a failing program (block protect set after boot) fails the save cleanly, with a message, and the slot stays invalid
    run_idle(10000);
    fd.protect = true;
    make_screen(5);
    CHECK(shots_request("OSC", ms_now()));
    for (unsigned i = 0; i < 4000 && shots_busy(); i++) pass();
    CHECK(!shots_busy() && take() && strcmp(msg, "Save failed") == 0 && !hw_on);
    CHECK(shots_count() == 2);
    fd.protect = false;
    save(6, "OSC");
    CHECK(take() && strcmp(msg, "Saved 3/20") == 0 && stream_is(3, 6, "OSC"));
}

// A reader of the oldest shot while saves recycle its slot: the erase and the save that needs it wait for the reader
static void reader_and_recycle(void) {
    fresh();
    for (unsigned k = 1; k <= 20; k++) save(k, "OSC");
    CHECK(shots_count() == 20);
    CHECK(shots_stream_begin(1));
    CHECK(shots_request("OSC", ms_now()));  // the 21st goes to the blank slot: no conflict with the reader
    while (shots_busy()) pass();
    CHECK(shots_count() == 20);  // 21 valid, the oldest not listed any more
    unsigned long e = fd.erases;
    for (unsigned i = 0; i < 300; i++) pass();  // the reader's shot (seq 1) is next to be recycled but is being read
    CHECK(fd.erases == e);
    CHECK(!shots_request("OSC", ms_now()) && take());  // the save after it would need that slot
    uint8_t h[16];
    CHECK(shots_read(0, h, sizeof h) && memcmp(h, "\x89PNG", 4) == 0);
    shots_stream_end();
    run_idle(5000);
    CHECK(fd.erases > e);
    CHECK(shots_count() == 20);
    save(22, "OSC");
    CHECK(shots_count() == 20 && stream_is(20, 22, "OSC") && stream_is(1, 3, "OSC"));
}

static void clear_all(void) {
    fresh();
    for (unsigned k = 1; k <= 25; k++) save(k, "OSC");
    CHECK(shots_clear() && shots_count() == 0);
    CHECK(shots_active() && !shots_clear());
    unsigned n = run_idle(100000);
    printf("  clear: %u passes\n", n);
    for (uint32_t a = DF_SHOT_BASE; a < DF_SHOT_END; a++) {
        if (fd_mem[a] != 0xFF) {
            CHECK(!"a slot is not blank after Clear");
            break;
        }
    }
    CHECK(shots_count() == 0 && fd_clean_shots());
    save(1, "OSC");
    struct shot_info i;
    CHECK(shots_info(1, &i) && i.seq == 1 && stream_is(1, 1, "OSC"));
}

static void damage(void) {
    fresh();
    save(1, "OSC");
    save(2, "OSC");
    save(3, "OSC");
    // a bit gone from the file: the header is intact, the CRC of the file says so (the SCPI reply refuses it)
    uint32_t a2 = DF_SHOT_BASE + DF_SHOT_SLOT_BYTES + 0x100 + 300;
    fd_poke(a2, fd_mem[a2] ^ 1U);
    CHECK(shots_verify(1) && !shots_verify(2) && shots_verify(3));
    // a bit gone from a header: the slot is not a shot
    fd_poke(DF_SHOT_BASE + 2 * DF_SHOT_SLOT_BYTES + 9, fd_mem[DF_SHOT_BASE + 2 * DF_SHOT_SLOT_BYTES + 9] ^ 0x80U);
    fd_power_cycle();
    boot();
    run_idle(10000);
    CHECK(shots_count() == 2);
    save(4, "OSC");  // numbered past the newest valid one; goes after it, over the damaged slot's neighbour
    CHECK(shots_count() == 3 && stream_is(3, 4, "OSC"));
}

// Power cut at one step of a save over three earlier shots: those stay as they were, the new one is whole or not there
static void cut_case(long k, int tear, bool *saw_new, bool *saw_none) {
    fresh();
    save(1, "OSC");
    save(2, "OSC");
    save(3, "DMM");
    run_idle(10000);
    fd.tear = tear;
    fd.steps = 0;
    fd.budget = k;
    make_screen(77);
    bool asked = shots_request("AG", ms_now());
    for (unsigned n = 0; asked && n < 100000 && !fd.cut && (shots_active() || shots_busy()); n++) pass();
    fd_power_cycle();
    fd.tear = 0;
    boot();
    run_idle(100000);
    unsigned c = shots_count();
    CHECK(c == 3 || c == 4);
    CHECK(stream_is(1, 1, "OSC") && stream_is(2, 2, "OSC") && stream_is(3, 3, "DMM"));
    if (c == 4) {
        CHECK(stream_is(4, 77, "AG") && shots_verify(4));
        *saw_new = true;
    } else {
        *saw_none = true;
    }
    // life goes on: the next save works and is whole, whatever the cut left in the slot
    save(88, "OSC");
    CHECK(take());
    c = shots_count();
    CHECK(c == 4 || c == 5);
    CHECK(stream_is(c, 88, "OSC") && shots_verify(c));
    CHECK(fd_clean_shots() && fd.violations == 0);
}

static void power_cuts(void) {
    fresh();
    save(1, "OSC");
    save(2, "OSC");
    save(3, "DMM");
    run_idle(10000);
    fd.steps = 0;
    make_screen(77);
    shots_request("AG", ms_now());
    while (shots_active() || shots_busy()) pass();
    unsigned long total = fd.steps;
    printf("  a save and the erase ahead take %lu chip steps\n", total);
    CHECK(total > 2000);
    bool saw_new = false, saw_none = false;
    unsigned cases = 0;
    for (int tear = 0; tear < 2; tear++) {
        // the first steps, every Nth through the file, then each step around the header and the erase ahead
        for (long k = 0; k < 60; k++, cases++) cut_case(k, tear, &saw_new, &saw_none);
        long stride = (long)total / 120 + 1;
        for (long k = 60; k < (long)total - 200; k += stride, cases++) cut_case(k, tear, &saw_new, &saw_none);
        for (long k = (long)total - 200; k < (long)total + 2; k += (tear ? 2 : 1), cases++) cut_case(k, tear, &saw_new, &saw_none);
    }
    printf("  %u cut points; the new shot was whole in some, absent in others\n", cases);
    CHECK(saw_new && saw_none);
}

// Abort at power-off: the half-written slot is no shot, the read-back is ended, and the next save is fine
static void abort_save(void) {
    fresh();
    save(1, "OSC");
    make_screen(2);
    CHECK(shots_request("OSC", ms_now()));
    for (unsigned i = 0; i < 150; i++) pass();
    CHECK(shots_busy() && hw_on);
    shots_abort();
    CHECK(!shots_busy() && !hw_on && take() && strcmp(msg, "Save canceled") == 0);
    CHECK(shots_count() == 1);
    save(3, "OSC");
    CHECK(shots_count() == 2 && stream_is(2, 3, "OSC") && stream_is(1, 1, "OSC"));
}

// --- SCPI ---

static char *reply_text(const char *cmd, scpi_out_t *out, char *buf, size_t cap, bool *replied) {
    char line[64];
    snprintf(line, sizeof line, "%s", cmd);
    *out = (scpi_out_t){.buf = buf, .cap = cap};
    *replied = scpi_execute(line, strlen(line), out);
    buf[out->len < cap ? out->len : cap - 1] = 0;  // the reply as text
    return buf;
}

// MMEM:DATA? of shot K by its name in the list
static const char *data_cmd(unsigned k) {
    static char line[64];
    struct shot_info i = {0};
    shots_info(k, &i);
    snprintf(line, sizeof line, "MMEM:DATA? \"SCREENSHOTS/SHOT%04u.PNG\"", (unsigned)(i.seq % 10000U));
    return line;
}

static void scpi_cmds(void) {
    fresh();
    scpi_init("TEST", "0");
    shots_scpi_register();
    char buf[512];
    scpi_out_t out;
    bool r;
    reply_text("MMEM:CAT? \"SCREENSHOTS\"", &out, buf, sizeof buf, &r);
    CHECK(r && strcmp(buf, "0,0\n") == 0);
    for (unsigned k = 1; k <= 20; k++) save(k, k % 2 ? "OSC" : "DMM");
    reply_text(":SAVe:SHOT:LIST?", &out, buf, sizeof buf, &r);
    CHECK(r && strcmp(buf, "error\n") == 0);  // retired for MMEM (one dialect)
    reply_text(":save:shot:stat?", &out, buf, sizeof buf, &r);
    CHECK(r && strstr(buf, "count=20"));
    size_t wn = expect_png(3, want_png);
    // OpenOSC's names: MMEM:CAT? pages of 10, oldest first, named as on the USB drive; MMEM:DATA? the same file as a block
    reply_text("MMEM:CAT? \"SCREENSHOTS\"", &out, buf, sizeof buf, &r);
    CHECK(r && strncmp(buf, "20,10,\"SHOT0001.PNG\",", 21) == 0 && strstr(buf, "\"SHOT0010.PNG\",") && !strstr(buf, "SHOT0011"));
    reply_text("MMEM:CAT? \"SCREENSHOTS\",15", &out, buf, sizeof buf, &r);
    CHECK(r && strncmp(buf, "20,5,\"SHOT0016.PNG\",", 20) == 0 && strstr(buf, "\"SHOT0020.PNG\","));
    reply_text("MMEM:CAT? \"SCREENSHOTS\",25", &out, buf, sizeof buf, &r);
    CHECK(r && strcmp(buf, "20,0\n") == 0);
    reply_text("mmem:cat? \"LOGS\",0", &out, buf, sizeof buf, &r);
    CHECK(r && strcmp(buf, "0,0\n") == 0);
    reply_text("MMEM:CAT? \"NOPE\"", &out, buf, sizeof buf, &r);
    CHECK(r && strcmp(buf, "error\n") == 0);
    reply_text("MMEM:DATA? \"SCREENSHOTS/SHOT0003.PNG\"", &out, buf, sizeof buf, &r);
    {
        char head[16];
        snprintf(head, sizeof head, "#9%09zu", wn);
        CHECK(r && !out.raw && out.tail_nl && out.len == 11 && memcmp(buf, head, 11) == 0 && out.ext_len == wn && !out.more &&
              memcmp(out.ext, want_png, wn) == 0);
    }
    reply_text("MMEM:DATA? \"SCREENSHOTS/SHOT0099.PNG\"", &out, buf, sizeof buf, &r);
    CHECK(r && strcmp(buf, "error\n") == 0);
    reply_text("MMEM:DATA? \"LOGS/SHOT0003.PNG\"", &out, buf, sizeof buf, &r);
    CHECK(r && strcmp(buf, "error\n") == 0);
    CHECK(shots_request("OSC", ms_now()));  // no reader is left: a save is accepted
    while (shots_busy()) pass();
    take();
    // a noise screen is a 40 KB file: streamed in blocks, the reader holds its slot
    save(200, "OSC");
    take();
    wn = expect_png(200, want_png);
    CHECK(wn > 38000);
    reply_text(data_cmd(20), &out, buf, sizeof buf, &r);
    CHECK(r && !out.raw && out.len == 11 && out.ext && memcmp(out.ext, "\x89PNG", 4) == 0 && out.more);
    static uint8_t got[PNG_FILE_MAX + 4096];
    size_t n = out.ext_len;
    memcpy(got, out.ext, n);
    unsigned refills = 0;
    CHECK(!shots_clear());
    while (out.more && n < wn) {  // as usb.c: the transport has sent everything it was given
        const uint8_t *next = NULL;
        size_t m = out.more(NULL, 0, &next);
        CHECK(m > 0 && next);
        if (!m || !next) break;
        memcpy(got + n, next, m);
        n += m;
        refills++;
    }
    CHECK(n == wn && memcmp(got, want_png, wn) == 0);
    printf("  MMEM:DATA? gave %zu bytes in %u refills\n", n, refills);
    // a dropped reply ends the reader
    reply_text(data_cmd(20), &out, buf, sizeof buf, &r);
    CHECK(r && out.more && !shots_clear());
    CHECK(out.more(NULL, 0, NULL) == 0);
    CHECK(shots_clear());
    run_idle(100000);
    // errors
    reply_text("MMEM:DATA? \"SCREENSHOTS/SHOT0001.PNG\"", &out, buf, sizeof buf, &r);
    CHECK(r && strcmp(buf, "error\n") == 0);  // nothing there after the clear
    reply_text("MMEM:CAT? \"SCREENSHOTS\"", &out, buf, sizeof buf, &r);
    CHECK(strcmp(buf, "0,0\n") == 0);
    save(1, "OSC");
    uint32_t a = DF_SHOT_BASE + 0x100 + 50;
    fd_poke(a, fd_mem[a] ^ 0x01U);  // a damaged file is refused
    reply_text(data_cmd(1), &out, buf, sizeof buf, &r);
    CHECK(r && strcmp(buf, "error\n") == 0 && shots_clear());
    reply_text(":SAVe:SHOT:CLEar", &out, buf, sizeof buf, &r);
    CHECK(!r);
}

// The live read-back (DISP:DATA?): the settle time, the piece placed after the reserve the caller keeps (usb.c's unsent
// rest), the same bytes as the writer's, a stop in the middle ends the read-back
static void scrpng_direct(void) {
    fd_reset();
    boot();
    make_screen(9);
    size_t wn = expect_png(9, want_png);
    memset(rbuf, 0xEE, sizeof rbuf);
    scrpng_start(&fake_hw, rbuf, pal13, PAL_CD, 1000);
    CHECK(scrpng_active() && hw_on);
    uint8_t *p;
    size_t n, total = 0;
    CHECK(scrpng_step(1050, 0, &p, &n) == SCRPNG_WAIT && scrpng_step(1099, 0, &p, &n) == SCRPNG_WAIT);
    unsigned pieces = 0;
    enum scrpng_r r;
    while ((r = scrpng_step(1100 + pieces, 37, &p, &n)) == SCRPNG_PIECE || r == SCRPNG_LAST) {
        CHECK(p == rbuf + 37 && n <= PNG_PIECE_MAX);
        memcpy(got_png + total, p, n);
        total += n;
        pieces++;
        if (r == SCRPNG_LAST) break;
    }
    CHECK(r == SCRPNG_LAST && pieces == 40 && total == wn && memcmp(got_png, want_png, wn) == 0);
    CHECK(!scrpng_active() && !hw_on && scrpng_timeouts() == 0 && scrpng_inexact() == 0);
    CHECK(scrpng_step(2000, 0, &p, &n) == SCRPNG_IDLE);
    scrpng_start(&fake_hw, rbuf, pal13, PAL_CD, 0);
    CHECK(scrpng_step(500, 0, &p, &n) == SCRPNG_PIECE);
    scrpng_stop();
    CHECK(!scrpng_active() && !hw_on);
    scrpng_stop();  // twice is fine
}

int main(void) {
    scrpng_direct();
    basics();
    inexact();
    no_stall();
    ring();
    refusals();
    reader_and_recycle();
    clear_all();
    damage();
    abort_save();
    scpi_cmds();
    power_cuts();
    printf("%s\n", fails ? "shots: FAILED" : "shots: OK");
    return fails != 0;
}
