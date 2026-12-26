// The loader's update commands (src/loader/update.c) on a fake flash, and its UART line receiver: the USB
// form, the acknowledged UART form with damaged, repeated and early lines, and lines that break the pacing.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "boardmap.h"
#include "crc32.h"
#include "flash.h"
#include "layout.h"
#include "scpi.h"
#include "update.h"

static int fails;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                          \
        }                                                     \
    } while (0)

// --- fake flash: from our first page to the end of the commit page; the loader's range starts at the board's APP_BASE ---

#define APP_BASE (boardmap()->app_base)
#define LEN_MAX (boardmap()->app_max)

#define FAKE_END (COMMIT_PAGE + FLASH_PAGE)
static uint8_t flash[FAKE_END - OURS_BASE];
#define mem (flash + (APP_BASE - OURS_BASE))  // the main image
#define MEM_SIZE (FAKE_END - APP_BASE)
static int erases, bad_writes;
static void (*erase_hook)(void);  // runs at each erase, where the real CPU stalls up to 800 ms

static bool writable(uint32_t addr, size_t n) {  // FLASH_FOR_LOADER's ranges
    return (addr >= APP_BASE && addr + n <= SLOT_A_BASE) || (addr >= COMMIT_PAGE && addr + n <= FAKE_END);
}

bool flash_erase_page(uint32_t addr) {
    if (addr % FLASH_PAGE || !writable(addr, FLASH_PAGE)) return bad_writes++, false;
    if (erase_hook) erase_hook();
    memset(mem + (addr - APP_BASE), 0xFF, FLASH_PAGE);
    erases++;
    return true;
}

bool flash_program(uint32_t addr, const void *data, size_t n) {
    if (addr % 2U || n % 2U || !writable(addr, n)) return bad_writes++, false;
    uint8_t *p = mem + (addr - APP_BASE);
    for (size_t i = 0; i < n; i++) {
        if (p[i] != 0xFF) return bad_writes++, false;  // onto erased flash only
    }
    memcpy(p, data, n);
    return true;
}

const uint8_t *update_flash(uint32_t addr) { return mem + (addr - APP_BASE); }

bool update_vectors_ok(uint32_t base, uint32_t limit) {  // as handoff_vectors_ok
    uint32_t sp, reset;
    memcpy(&sp, update_flash(base), 4);
    memcpy(&reset, update_flash(base + 4U), 4);
    return sp > 0x20000000U && sp <= 0x2000FFF0U && sp % 8U == 0 && (reset & 1U) && reset - 1U >= base &&
           reset - 1U < limit;
}

void update_feed(void) {}

// --- helpers ------------------------------------------------------------------------------------------------

static char reply[512];

static const char *run(const char *line) {
    static char copy[SCPI_LINE_MAX + 1];  // scpi_execute parses in place
    size_t n = strlen(line);
    if (n > SCPI_LINE_MAX) n = SCPI_LINE_MAX;
    memcpy(copy, line, n);
    copy[n] = '\0';
    scpi_out_t out = {.buf = reply, .cap = sizeof reply};
    if (!scpi_execute(copy, n, &out)) return NULL;
    reply[out.len] = '\0';
    char *nl = strchr(reply, '\n');
    if (nl) *nl = '\0';
    return reply;
}

static bool replies(const char *line, const char *want) {
    const char *got = run(line);
    if (got && strcmp(got, want) == 0) return true;
    printf("  %.40s... -> %s (want %s)\n", line, got ? got : "(none)", want);
    return false;
}

static char line[600];

static const char *data_line(const uint8_t *img, uint32_t off, size_t n, bool acked) {
    int k = snprintf(line, sizeof line, acked ? ":LOAD:DATA? %lu," : ":LOADer:DATA %lu,", (unsigned long)off);
    for (size_t i = 0; i < n; i++) k += snprintf(line + k, sizeof line - (size_t)k, "%02X", img[off + i]);
    if (acked) snprintf(line + k, sizeof line - (size_t)k, ",%08X", (unsigned)crc32(0, img + off, n));
    return line;
}

static void put_tag(uint8_t *img, uint32_t link) {
    struct app_tag t = {APP_TAG_MAGIC, link};
    memcpy(img + APP_TAG_OFF, &t, sizeof t);
}

static uint8_t *make_image(size_t n) {
    uint8_t *img = malloc(n);
    for (size_t i = 0; i < n; i++) img[i] = (uint8_t)(i * 7U + (i >> 8));
    uint32_t sp = 0x2000F000U, reset = APP_BASE + 0x101U;
    memcpy(img, &sp, 4);
    memcpy(img + 4, &reset, 4);
    if (boardmap()->is_1m && n >= APP_TAG_OFF + 8U) put_tag(img, APP_BASE);  // there a tag is required; here as up to 0.24
    return img;
}

// app.bin as built: the lead page, then PAYLOAD bytes linked at APP_LINK_BASE with their tag (lead.c)
static uint8_t *make_app_bin(size_t payload) {
    uint8_t *img = malloc(LEAD_SIZE + payload), *p = img + LEAD_SIZE;
    memset(img, 0xFF, LEAD_SIZE);
    for (size_t i = 0; i < payload; i++) p[i] = (uint8_t)(i * 5U + (i >> 9));
    uint32_t vectors[2] = {0x2000F000U, APP_LINK_BASE + 0x201U};
    struct lead_tag t = {LEAD_TAG_MAGIC, LEAD_VERSION, APP_LINK_BASE};
    memcpy(img, vectors, 8);
    memcpy(img + LEAD_TAG_OFF, &t, sizeof t);
    memcpy(p, vectors, 8);
    put_tag(p, APP_LINK_BASE);
    return img;
}

static void begin(const uint8_t *img, size_t n) {
    char cmd[64];
    snprintf(cmd, sizeof cmd, ":LOADer:BEGin %zu,%08X;:SYSTem:ERRor?", n, (unsigned)crc32(0, img, n));
    CHECK(replies(cmd, "0,\"No error\""));
}

static bool committed(const uint8_t *img, size_t n) {
    const char *why = "";
    return update_image_ok(&why) && memcmp(mem, img, n) == 0;
}

// --- tests --------------------------------------------------------------------------------------------------

static void feed(struct line_rx *r, const char *s) {
    for (; *s; s++) line_rx_byte(r, *s, false);
}

static void test_line_rx(void) {
    static struct line_rx r;
    const char *l;
    feed(&r, "*IDN?\r\n");
    CHECK((l = line_rx_peek(&r)) && strcmp(l, "*IDN?") == 0 && r.lost == 0);
    feed(&r, "LOG?\nSTAT?\n");  // queued behind it, in order
    CHECK(strcmp(line_rx_peek(&r), "*IDN?") == 0);
    line_rx_release(&r);
    CHECK(strcmp(line_rx_peek(&r), "LOG?") == 0);
    line_rx_release(&r);
    CHECK(strcmp(line_rx_peek(&r), "STAT?") == 0);
    line_rx_release(&r);
    CHECK(line_rx_peek(&r) == NULL && r.lost == 0);
    for (unsigned i = 0; i < LINE_RX_SLOTS + 2; i++) feed(&r, "A\n");  // the ring keeps LINE_RX_SLOTS - 1 lines
    CHECK(r.lost == 3);
    for (unsigned i = 0; i < LINE_RX_SLOTS - 1; i++) {
        CHECK((l = line_rx_peek(&r)) && strcmp(l, "A") == 0);
        line_rx_release(&r);
    }
    CHECK(line_rx_peek(&r) == NULL);
    for (const char *s = "STAT?\n"; *s; s++) line_rx_byte(&r, *s, *s == 'A');  // a byte lost before 'A'
    CHECK(line_rx_peek(&r) == NULL && r.lost == 4);
    feed(&r, "ID?\n");  // the next line is fine
    CHECK((l = line_rx_peek(&r)) && strcmp(l, "ID?") == 0);
    line_rx_release(&r);
    for (int i = 0; i < SCPI_LINE_MAX + 5; i++) line_rx_byte(&r, 'x', false);  // too long
    line_rx_byte(&r, '\n', false);
    CHECK(line_rx_peek(&r) == NULL && r.lost == 5);
    for (int i = 0; i < SCPI_LINE_MAX; i++) line_rx_byte(&r, 'y', false);  // just fits
    line_rx_byte(&r, '\n', false);
    CHECK((l = line_rx_peek(&r)) && strlen(l) == SCPI_LINE_MAX && r.lost == 5);
    line_rx_release(&r);
    for (unsigned i = 0; i < 3 * LINE_RX_SLOTS; i++) {  // the indices wrap around the ring
        feed(&r, "W\n");
        CHECK(strcmp(line_rx_peek(&r), "W") == 0);
        line_rx_release(&r);
    }
}

static void test_usb_form(void) {
    size_t n = 5001;  // odd, and not a page multiple
    uint8_t *img = make_image(n);
    begin(img, n);
    for (uint32_t off = 0; off < n; off += 112) {
        CHECK(run(data_line(img, off, n - off < 112 ? n - off : 112, false)) == NULL);
    }
    CHECK(replies(":LOADer:END?", "OK"));
    CHECK(committed(img, n));
    CHECK(update_vectors_ok(APP_BASE, APP_BASE + (uint32_t)n));
    CHECK(run(":LOADer:RUN") == NULL && update_run_requested());

    begin(img, n);  // the commit record goes first
    const char *why = "";
    CHECK(!update_image_ok(&why) && strcmp(why, "no committed image") == 0);
    CHECK(run(data_line(img, 0, 112, false)) == NULL);
    CHECK(run(data_line(img, 224, 112, false)) == NULL);  // a gap ends the job
    CHECK(replies(":LOADer:STATus?", "FAILED,112,5001,\"data out of order\""));
    CHECK(replies(":LOADer:END?", "error"));
    CHECK(run(":LOADer:RUN") == NULL);  // refused: nothing committed
    CHECK(replies(":LOADer:STATus?", "FAILED,112,5001,\"no committed image\""));
    while (scpi_error_pop()) {
    }
    free(img);
}

static void test_uart_form(void) {
    size_t n = 140000;  // a main image's size, 69 pages
    uint8_t *img = make_image(n);
    begin(img, n);
    int lines = 0, resent = 0;
    char want[16];
    for (uint32_t off = 0; off < n;) {
        size_t k = n - off < 112 ? n - off : 112;
        data_line(img, off, k, true);
        CHECK(strlen(line) <= SCPI_LINE_MAX);  // with a 6-digit offset too
        if (lines % 97 == 5) {  // a damaged line: one digit changed, the CRC no longer matches
            line[30] = line[30] == '0' ? '1' : '0';
            snprintf(want, sizeof want, "%lu", (unsigned long)off);
            CHECK(replies(line, want));
            resent++;
            lines++;  // the next pass sends it intact
            continue;
        }
        snprintf(want, sizeof want, "%lu", (unsigned long)(off + k));
        CHECK(replies(line, want));
        if (lines % 101 == 7) {  // the ack was lost: the host sends the line again, nothing changes
            CHECK(replies(line, want));
            resent++;
        }
        lines++;
        off += (uint32_t)k;
    }
    CHECK(resent > 20);
    snprintf(want, sizeof want, "%zu", n);
    CHECK(replies(data_line(img, 0, 16, true), want));  // early offset: only the count comes back
    CHECK(replies(":LOADer:STATus?", "RECEIVING,140000,140000,\"receiving\""));
    CHECK(replies(":LOADer:END?", "OK"));
    CHECK(committed(img, n));
    CHECK(bad_writes == 0);

    begin(img, 200);  // more than announced fails, and is not stored
    CHECK(replies(data_line(img, 0, 112, true), "112"));
    CHECK(replies(data_line(img, 112, 112, true), "error"));
    CHECK(replies(":LOADer:STATus?", "FAILED,112,200,\"data past the announced length\""));
    CHECK(replies(data_line(img, 112, 88, true), "error"));  // FAILED: start again with BEGin

    img[100] ^= 1;  // a CRC that doesn't match what was announced
    char cmd[64];
    snprintf(cmd, sizeof cmd, ":LOADer:BEGin 200,%08X", (unsigned)crc32(0, img, 200));
    img[100] ^= 1;
    CHECK(run(cmd) == NULL);
    CHECK(replies(data_line(img, 0, 112, true), "112"));
    CHECK(replies(data_line(img, 112, 88, true), "200"));
    CHECK(replies(":LOADer:END?", "error"));
    CHECK(replies(":LOADer:STATus?", "FAILED,200,200,\"CRC mismatch after writing\""));
    while (scpi_error_pop()) {  // END?'s -200
    }
    CHECK(replies(":LOADer:BEGin 7,0;:SYSTem:ERRor?", "-224,\"Illegal parameter value\""));  // too short
    CHECK(replies(":LOADer:STATus?", "FAILED,200,200,\"CRC mismatch after writing\""));  // unchanged
    while (scpi_error_pop()) {
    }
    free(img);
}

// --- base64 lines (:LOADer:PUT, PUT?) -------------------------------------------------------------------------

static void b64(const uint8_t *p, size_t n, char *out) {  // RFC 4648 alphabet, no padding
    static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0U) | (i + 2 < n ? p[i + 2] : 0U);
        size_t chars = n - i >= 3 ? 4 : n - i + 1;
        for (size_t k = 0; k < chars; k++) out[o++] = a[(v >> (18 - 6 * k)) & 63U];
    }
    out[o] = '\0';
}

static const char *put_line(const uint8_t *img, uint32_t off, size_t n, bool acked) {
    char text[300];
    b64(img + off, n, text);
    snprintf(line, sizeof line, ":LOAD:PUT%s %lu,%s,%08X", acked ? "?" : "", (unsigned long)off, text,
             (unsigned)crc32(0, img + off, n));
    return line;
}

static void test_b64(void) {
    uint8_t *img = make_image(400);
    for (size_t n = 264; n <= 266; n++) {  // lengths 0, 1 and 2 past a multiple of 3; 264 just holds the image's tag
        char want[8];
        begin(img, n);
        CHECK(replies(put_line(img, 0, UPDATE_PUT_MAX, true), "171"));
        snprintf(want, sizeof want, "%zu", n);
        CHECK(replies(put_line(img, 171, n - 171, true), want));
        CHECK(replies(":LOADer:END?", "OK") && committed(img, n));
    }
    begin(img, 100);
    CHECK(replies(":LOAD:PUT? 0,AB,D202EF8D", "0"));  // trailing bits not zero: byte 0 of the image is 0x00
    CHECK(replies(":LOAD:PUT? 0,A,D202EF8D", "0"));  // 1 mod 4 characters
    CHECK(replies(":LOAD:PUT? 0,AA==,D202EF8D", "0"));  // padding is not sent
    CHECK(replies(":LOAD:PUT? 0,A!,D202EF8D", "0"));
    CHECK(replies(":LOAD:PUT? 0,AA,D202EF8E", "0"));  // wrong CRC
    CHECK(replies(":LOAD:PUT? 0,,D202EF8D", "0"));
    CHECK(replies(":LOAD:PUT? 0,AA", "0"));  // no CRC
    CHECK(replies(":LOAD:PUT? 0,AA,D202EF8D", "1"));  // byte 0x00
    CHECK(replies(":LOADer:PUT?", "1"));  // a bare query only reports (and syncs)
    CHECK(replies(":LOADer:WINdow?", "8192,171"));
    // 172 bytes: more than a line may hold
    begin(img, 400);
    CHECK(replies(put_line(img, 0, 172, true), "0"));
    CHECK(replies(put_line(img, 0, 171, true), "171"));
    while (scpi_error_pop()) {
    }
    free(img);
}

// A set-form line never reaches flash: only the sync (PUT?, DATA?, END?) writes the complete pages.
static void test_put_no_erase(void) {
    size_t n = 20000;
    uint8_t *img = make_image(n);
    memset(mem, 0xFF, MEM_SIZE);
    begin(img, n);
    int e0 = erases;
    uint32_t off = 0;
    while (off < 4200) {
        size_t k = n - off < UPDATE_PUT_MAX ? n - off : UPDATE_PUT_MAX;
        CHECK(run(put_line(img, off, k, false)) == NULL);
        off += (uint32_t)k;
    }
    CHECK(erases == e0 && off == 4275);  // two whole pages are waiting, nothing written
    CHECK(run(put_line(img, 0, 171, false)) == NULL && erases == e0);  // a repeat changes nothing
    CHECK(replies(":LOADer:PUT?", "4275"));
    CHECK(erases == e0 + 2);
    CHECK(memcmp(mem, img, 4096) == 0 && mem[4096] == 0xFF);
    CHECK(replies(":LOADer:PUT?", "4275") && erases == e0 + 2);  // asked again: nothing more to write
    // more than the window since the last sync: the lines beyond it are ignored, not stored or failed
    while (off < n) {
        size_t k = n - off < UPDATE_PUT_MAX ? n - off : UPDATE_PUT_MAX;
        run(put_line(img, off, k, false));
        off += (uint32_t)k;
        if (off - 4096 > UPDATE_WINDOW + 400) break;
    }
    char want[16];
    uint32_t held = 4096 + UPDATE_WINDOW;  // the last line that fit ended at or below this
    const char *got = run(":LOADer:PUT?");
    CHECK(got && strtoul(got, NULL, 10) <= held && strtoul(got, NULL, 10) > held - UPDATE_PUT_MAX);
    uint32_t have = (uint32_t)strtoul(got, NULL, 10);
    while (have < n) {  // go on from the reported count
        size_t k = n - have < UPDATE_PUT_MAX ? n - have : UPDATE_PUT_MAX;
        snprintf(want, sizeof want, "%lu", (unsigned long)(have + k));
        CHECK(replies(put_line(img, have, k, true), want));
        have += (uint32_t)k;
    }
    CHECK(replies(":LOADer:END?", "OK") && committed(img, n));
    CHECK(bad_writes == 0);
    free(img);
}

// --- windows through the line receiver ------------------------------------------------------------------------

static struct line_rx rx;
static char ack[64];
static bool got_ack;
static int bytes_at_erase;  // erases that found more than the asking line queued or half received

static void loader_poll(void) {  // as loader.c's uart_poll
    const char *l;
    while ((l = line_rx_peek(&rx))) {
        scpi_out_t out = {.buf = reply, .cap = sizeof reply};
        if (scpi_execute((char *)(uintptr_t)l, strlen(l), &out)) {
            reply[out.len] = '\0';
            CHECK(snprintf(ack, sizeof ack, "%s", reply) < (int)sizeof ack);
            got_ack = true;
        }
        line_rx_release(&rx);
    }
}

static void erase_probe(void) {
    if (rx.head - rx.tail > 1U || rx.len != 0) bytes_at_erase++;
}

struct faults {
    int poll_every;  // lines between the loader's polls (its main loop)
    unsigned drop, damage, lose_byte, lose_ack;  // chances in 1000: per line, and per window for the ack
};

static uint32_t rng = 12345;
static bool chance(unsigned per_mille) {
    rng = rng * 1664525U + 1013904223U;
    return (rng >> 16) % 1000U < per_mille;
}

// The host side of oscupdate.py's windowed send: lines of a window back to back, the last one PUT?
static int windowed(const uint8_t *img, size_t n, size_t window, struct faults f, int *lines, int *windows) {
    uint32_t off = 0;
    int stalls = 0;
    *lines = *windows = 0;
    while (off < n) {
        uint32_t end = (off / (uint32_t)window + 1U) * (uint32_t)window;
        if (end > n) end = (uint32_t)n;
        got_ack = false;
        int sent = 0;
        for (uint32_t o = off; o < end;) {
            size_t k = end - o < UPDATE_PUT_MAX ? end - o : UPDATE_PUT_MAX;
            put_line(img, o, k, o + k == end);
            char text[SCPI_LINE_MAX + 2];
            CHECK(snprintf(text, sizeof text, "%s", line) < (int)sizeof text);
            (*lines)++;
            bool lose_byte = chance(f.lose_byte);
            if (chance(f.drop)) {
                // lost on the way
            } else {
                if (chance(f.damage)) text[24] = text[24] == 'A' ? 'B' : 'A';
                for (size_t i = 0; text[i]; i++) line_rx_byte(&rx, text[i], lose_byte && i == 10);
                line_rx_byte(&rx, '\r', false);
                line_rx_byte(&rx, '\n', false);
            }
            if (f.poll_every && ++sent % f.poll_every == 0) loader_poll();
            o += (uint32_t)k;
        }
        loader_poll();
        (*windows)++;
        if (!got_ack || chance(f.lose_ack)) {  // timeout: ask where it stands
            got_ack = false;
            (*windows)++;  // a round trip more than a clean run
            const char *ping = ":LOAD:PUT?";
            for (size_t i = 0; ping[i]; i++) line_rx_byte(&rx, ping[i], false);
            line_rx_byte(&rx, '\n', false);
            loader_poll();
            if (!got_ack) return -1;
        }
        uint32_t got = (uint32_t)strtoul(ack, NULL, 10);
        stalls = got > off ? 0 : stalls + 1;
        if (stalls >= 8 || got > n) return -1;
        off = got;
    }
    return 0;
}

static void test_window(void) {
    static const struct {
        size_t n, window;
        struct faults f;
        bool faulty;
    } cases[] = {
        {140000, 4096, {3, 0, 0, 0, 0}, false},   // the loader polls every 3 lines: nothing lost
        {140000, 2048, {1, 0, 0, 0, 0}, false},   // one page a window
        {140000, 8192, {2, 0, 0, 0, 0}, false},   // the whole buffer
        {4096 * 3, 4096, {3, 0, 0, 0, 0}, false}, // ends on a window and a page: no partial page
        {139999, 4096, {3, 0, 0, 0, 0}, false},   // odd length: the last page is padded
        {140000, 4096, {3, 40, 0, 0, 0}, true},   // lines lost on the way
        {140000, 4096, {3, 0, 40, 0, 0}, true},   // lines damaged (CRC)
        {140000, 4096, {3, 0, 0, 40, 0}, true},   // a byte lost in the UART (receive error flag)
        {140000, 4096, {3, 0, 0, 0, 300}, true},    // acknowledgements lost: the host asks again
        {140000, 4096, {7, 0, 0, 0, 0}, true},    // the loader is slow to poll: the ring drops lines
        {140000, 4096, {3, 20, 20, 20, 150}, true}, // everything at once
    };
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        size_t n = cases[c].n;
        uint8_t *img = make_image(n);
        memset(mem, 0xFF, MEM_SIZE);
        erases = 0;
        bytes_at_erase = 0;
        begin(img, n);
        erase_hook = erase_probe;
        memset(&rx, 0, sizeof rx);
        int lines, windows;
        int r = windowed(img, n, cases[c].window, cases[c].f, &lines, &windows);
        erase_hook = NULL;
        printf("  window case %zu: %zu bytes in windows of %zu: %d lines, %d windows, %u lines lost by the receiver\n", c,
               n, cases[c].window, lines, windows, (unsigned)rx.lost);
        CHECK(r == 0);
        CHECK(bytes_at_erase == 0);  // the CPU never stalled with bytes arriving
        int clean = (int)((n + cases[c].window - 1) / cases[c].window);
        CHECK(cases[c].faulty ? windows > clean : windows == clean && rx.lost == 0);
        CHECK(replies(":LOADer:END?", "OK") && committed(img, n));
        CHECK(erases == 1 + (int)((n + FLASH_PAGE - 1) / FLASH_PAGE));  // the commit page, then each page once
        CHECK(bad_writes == 0);
        free(img);
    }
}

// --- :LOADer:LAYout? and the rehearsal (the migration image's mailbox LOAT: every check as real, no flash touched) ---

static void send_image(const uint8_t *img, size_t n) {  // the acknowledged one-line-at-a-time form
    char want[16];
    for (uint32_t off = 0; off < n;) {
        size_t k = n - off < 112 ? n - off : 112;
        snprintf(want, sizeof want, "%lu", (unsigned long)(off + k));
        CHECK(replies(data_line(img, off, k, true), want));
        off += (uint32_t)k;
    }
}

#ifdef BOARD_HDS242S_V12
#define LAYOUT_1M "0800D800,401408"  // up to the V12's slot A
#else
#define LAYOUT_1M "0800D800,389120"
#endif
// V3: the image after the board's stage 0, up to slot A
static const char *layout_reply(int dry) {
    static char s[40];
    snprintf(s, sizeof s, "%s,3,%d", boardmap()->is_1m ? LAYOUT_1M : "0800D000,391168", dry);
    return s;
}

static void test_layout_and_rehearsal(void) {
    CHECK(replies(":LOADer:LAYout?", layout_reply(0)));
    static uint8_t before[sizeof flash];
    size_t n = 60001;
    uint8_t *img = make_image(n);
    update_set_dry_run(true);
    CHECK(update_dry_run() && replies(":LOADer:LAYout?", layout_reply(1)));
    // a good image: counted and checked as real, nothing erased or programmed, the commit page as it was
    memset(mem, 0xFF, MEM_SIZE);
    memcpy(before, mem, MEM_SIZE);
    int e0 = erases;
    begin(img, n);
    send_image(img, n);
    CHECK(replies(":LOADer:END?", "OK"));
    CHECK(replies(":LOADer:STATus?", "DONE,60001,60001,\"rehearsal done, nothing written\""));
    CHECK(memcmp(before, mem, MEM_SIZE) == 0 && erases == e0 && bad_writes == 0);
    CHECK(run(":LOADer:RUN") == NULL && !update_run_requested());  // nothing to start
    CHECK(replies(":LOADer:STATus?", "FAILED,60001,60001,\"rehearsal: nothing to start\""));
    while (scpi_error_pop()) {
    }
    // the same through the windowed form
    begin(img, n);
    char want[16];
    for (uint32_t off = 0; off < n;) {  // PUT lines, a PUT? at the end of each 4 KB
        uint32_t end = off + 4096 < n ? off + 4096 : (uint32_t)n;
        for (uint32_t o = off; o < end; o += 171) {
            size_t k = end - o < 171 ? end - o : 171;
            run(put_line(img, o, k, o + 171 >= end));
        }
        off = end;
        snprintf(want, sizeof want, "%lu", (unsigned long)off);
        CHECK(strcmp(reply, want) == 0);
    }
    CHECK(replies(":LOADer:END?", "OK") && memcmp(before, mem, MEM_SIZE) == 0);
    // a wrong CRC, and an image linked at the V1 address, are refused as for a real update
    uint8_t *bad = make_image(n);
    bad[30000] ^= 1;
    char cmd[64];
    snprintf(cmd, sizeof cmd, ":LOADer:BEGin %zu,%08X", n, (unsigned)crc32(0, img, n));
    CHECK(run(cmd) == NULL);
    send_image(bad, n);
    CHECK(replies(":LOADer:END?", "error"));
    CHECK(replies(":LOADer:STATus?", "FAILED,60001,60001,\"CRC mismatch (rehearsal)\""));
    uint8_t *v1 = make_image(n);
    uint32_t reset = 0x08025000U + 0x101U;  // the migration image's own link address
    memcpy(v1 + 4, &reset, 4);
    snprintf(cmd, sizeof cmd, ":LOADer:BEGin %zu,%08X", n, (unsigned)crc32(0, v1, n));
    CHECK(run(cmd) == NULL);
    send_image(v1, n);
    CHECK(replies(":LOADer:END?", "error"));
    CHECK(replies(":LOADer:STATus?", "FAILED,60001,60001,\"not an image linked at APP_BASE\""));
    CHECK(memcmp(before, mem, MEM_SIZE) == 0);  // still nothing written
    while (scpi_error_pop()) {
    }
    update_set_dry_run(false);
    CHECK(replies(":LOADer:LAYout?", layout_reply(0)));
    // and out of the rehearsal an update writes as before
    begin(img, n);
    send_image(img, n);
    CHECK(replies(":LOADer:END?", "OK") && committed(img, n));
    free(img);
    free(bad);
    free(v1);
}

// What each board's loader takes: every kind of file, whole or without its first 2 KB, for real and as a rehearsal
static void test_files(void) {
    bool m1 = boardmap()->is_1m;
    size_t n = 30000;
    uint8_t *app = make_app_bin(n), *old = malloc(LEAD_SIZE + n), *other = make_app_bin(n);
    for (size_t i = 0; i < LEAD_SIZE + n; i++) old[i] = (uint8_t)(i * 11U + (i >> 7));
    uint32_t vectors[2] = {0x2000F000U, 0x0800D000U + 0x3001U};  // as up to 0.24: linked at 0x0800D000, code all along
    memcpy(old, vectors, 8);
    memcpy(old + LEAD_SIZE, vectors, 8);  // the worst chance: the bytes a strip leaves look like vectors
    put_tag(other + LEAD_SIZE, 0x08011000U);
    const struct {
        const char *name;
        const uint8_t *img;
        size_t n;
        bool ok;
    } files[] = {
        {"app.bin whole", app, LEAD_SIZE + n, !m1},
        {"app.bin without its lead page", app + LEAD_SIZE, n, m1},
        {"an old app.bin", old, LEAD_SIZE + n, !m1},
        {"an old app.bin cut", old + LEAD_SIZE, n, !m1},  // 512 KB: no tool cuts, and nothing tells it from an old one
        {"an image tagged for elsewhere", other + LEAD_SIZE, n, false},
    };
    for (int dry = 1; dry >= 0; dry--) {
        for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
            update_set_dry_run(dry);
            memset(mem, 0xFF, MEM_SIZE);
            begin(files[i].img, files[i].n);
            send_image(files[i].img, files[i].n);
            const char *got = run(":LOADer:END?"), *why = "";
            bool ok = got && strcmp(got, "OK") == 0;
            if (ok != files[i].ok) printf("  %s: %s%s\n", files[i].name, got ? got : "(none)", dry ? " (rehearsal)" : ""), fails++;
            if (!dry) CHECK(update_image_ok(&why) == files[i].ok);
            while (scpi_error_pop()) {
            }
        }
    }
    // The commit record alone doesn't start a wrong image: whatever wrote it (SWD), the same rule at every start
    if (m1) {
        struct commit c = {COMMIT_MAGIC, (uint32_t)(LEAD_SIZE + n), crc32(0, app, LEAD_SIZE + n), 0};
        c.check = ~(c.magic ^ c.length ^ c.crc);
        memset(mem, 0xFF, MEM_SIZE);
        memcpy(mem, app, LEAD_SIZE + n);
        memcpy(flash + (COMMIT_PAGE - OURS_BASE), &c, sizeof c);
        const char *why = "";
        CHECK(!update_image_ok(&why) && strcmp(why, "an image for another board") == 0);
    }
    free(app);
    free(old);
    free(other);
}

// Up to an older app.bin and back to the new one, on a 512 KB scope
static void test_down_and_up(void) {
    uint8_t *app = make_app_bin(50000), *old = make_image(41000);
    for (int i = 0; i < 4; i++) {
        const uint8_t *img = i % 2 ? old : app;
        size_t n = i % 2 ? 41000 : LEAD_SIZE + 50000;
        begin(img, n);
        send_image(img, n);
        CHECK(replies(":LOADer:END?", "OK") && committed(img, n));
        CHECK(!boardmap_of(flash)->is_1m);  // neither image passes for the 1 MB board's stage 0 at the next start
    }
    free(app);
    free(old);
}

static void test_length(void) {
    char cmd[64];
    snprintf(cmd, sizeof cmd, ":LOADer:BEGin %lu,00000000;:SYSTem:ERRor?", (unsigned long)LEN_MAX + 1);
    CHECK(run(cmd) && strncmp(reply, "0,", 2) != 0);
    while (scpi_error_pop()) {
    }
}

// Review C1: a job that stops getting lines ends as failed after UPDATE_STALL_MS, so the power key works again; any
// update line restarts the clock, and an idle or finished loader is never failed by it.
static void test_stall(void) {
    size_t n = 5000;
    uint8_t *img = make_image(n);
    uint32_t t = 1000U;
    update_poll(t);
    CHECK(!update_receiving());
    begin(img, n);
    update_poll(t);
    CHECK(update_receiving());
    t += UPDATE_STALL_MS - 1U;
    update_poll(t);
    CHECK(update_receiving());                               // just short of the limit
    CHECK(replies(data_line(img, 0, 112, true), "112"));     // a line: the clock starts again
    update_poll(t);                                          // the loop's next pass
    t += UPDATE_STALL_MS - 1U;
    update_poll(t);
    CHECK(update_receiving());
    CHECK(replies(":LOADer:STATus?", "RECEIVING,112,5000,\"receiving\""));  // a status query is not progress
    t += 1U;
    update_poll(t);
    CHECK(!update_receiving());
    CHECK(replies(":LOADer:STATus?", "FAILED,112,5000,\"no data for 30 s\""));
    CHECK(replies(data_line(img, 112, 112, true), "error"));  // the job is over: BEGin again
    while (scpi_error_pop()) {
    }
    t += 10U * UPDATE_STALL_MS;
    update_poll(t);
    CHECK(replies(":LOADer:STATus?", "FAILED,112,5000,\"no data for 30 s\""));
    begin(img, n);  // the clock starts at BEGin, wherever it stood
    t += 5U;
    update_poll(t);
    t += UPDATE_STALL_MS - 1U;
    update_poll(t);
    CHECK(update_receiving());
    for (uint32_t off = 0; off < n; off += 112) {
        uint32_t k = n - off < 112 ? (uint32_t)(n - off) : 112U;
        char want[12];
        snprintf(want, sizeof want, "%u", (unsigned)(off + k));
        CHECK(replies(data_line(img, off, k, true), want));
        update_poll(t);
        update_poll(t += 20000U);  // 20 s between lines: slow, but never 30 s without one
        CHECK(update_receiving());
    }
    CHECK(replies(":LOADer:END?", "OK") && committed(img, n));
    update_poll(t += 10U * UPDATE_STALL_MS);
    CHECK(replies(":LOADer:STATus?", "DONE,5000,5000,\"image committed\""));  // DONE stays DONE
    free(img);
}

static void all(void) {
    memset(mem, 0xFF, MEM_SIZE);
    CHECK(replies(":LOADer:DATA? 0,00,00000000", "error"));  // before BEGin
    CHECK(replies(":LOADer:PUT? 0,AA,D202EF8D", "error"));
    CHECK(run(":LOADer:PUT 0,AA,D202EF8D") == NULL);
    while (scpi_error_pop()) {
    }
    test_usb_form();
    test_uart_form();
    test_b64();
    test_put_no_erase();
    test_window();
    test_layout_and_rehearsal();
    test_files();
    if (!boardmap()->is_1m) test_down_and_up();
    test_length();
    test_stall();
}

int main(void) {
    scpi_init("SER", "loader test");
    update_register("test");
    CHECK(replies(":LOADer:STATus?", "IDLE,0,0,\"test\""));
    test_line_rx();
    memset(flash, 0xFF, sizeof flash);
    boardmap_init(flash);
    CHECK(!boardmap()->is_1m);
#ifndef BOARD_HDS242S_V12  // that build is for the 1 MB board alone
    all();
#endif
    memset(flash, 0xFF, sizeof flash);
    struct stage0_tag tag = {STAGE0_TAG_MAGIC, STAGE0_VERSION_1M};
    memcpy(flash + (STAGE0_BASE_1M - OURS_BASE) + STAGE0_TAG_OFF, &tag, sizeof tag);
    static uint8_t stage0[LEAD_SIZE];
    memcpy(stage0, flash + (STAGE0_BASE_1M - OURS_BASE), sizeof stage0);
    boardmap_init(flash);
    CHECK(boardmap()->is_1m);
    all();
    CHECK(memcmp(stage0, flash + (STAGE0_BASE_1M - OURS_BASE), sizeof stage0) == 0 && bad_writes == 0);  // through all of it
    printf("%s\n", fails ? "update: FAILED" : "update: OK");
    return fails != 0;
}
