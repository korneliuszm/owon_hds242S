// Feed the real shared DLOG callback with grouped Modbus items on a fake clock.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mbdiag.h"
#include "dlog_app.h"
#include "dlog.h"
#include "deepread.h"
#include "scope.h"
#include "scpi.h"
#include "keys.h"
#include "ui/gfx.h"
#include "frame.h"

#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                            \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)
static uint32_t now = UINT32_MAX - 1000, rate = 9600;
static bool fresh, logging, run = true;
static unsigned logged;
static void (*tap)(const struct decode_tap *);
uint32_t df_now_us(void) {
    return now;
}
uint32_t board_millis(void) {
    return now / 1000;
}
void scope_info(struct scope_info *s) {
    *s = (struct scope_info){.running = run, .state = run ? SCOPE_AUTO : SCOPE_STOP};
}
uint32_t decode_baud(void) {
    return rate;
}
bool decode_rx(void) {
    return false;
}
int decode_source(void) {
    return 1;
}
bool decode_modbus_inv(void) {
    return false;
}
enum decode_proto decode_proto(void) {
    return DECODE_MODBUS;
}
void decode_uart_format(struct uart_fmt *f) {
    *f = (struct uart_fmt){8, UART_PARITY_EVEN, 1};
}
void deep_set_fresh(bool on) {
    fresh = on;
}
void deep_set_clock(uint32_t (*fn)(void)) {
    (void)fn;
}
void deep_set_idle(void (*fn)(uint32_t)) {
    (void)fn;
}
void decode_set_tap(void (*fn)(const struct decode_tap *)) {
    tap = fn;
}
bool decode_scpi_ready(void) {
    return true;
}
int8_t *deep_buffer(void) {
    return NULL;
}
void dlog_init(void) {}
void dlog_set_clock(uint32_t (*fn)(void)) {
    (void)fn;
}
void dlog_count_capture(void) {}
bool dlog_running(void) {
    return logging;
}
bool dlog_start(uint8_t a, uint8_t b, uint32_t t) {
    (void)a;
    (void)b;
    (void)t;
    return logging = true;
}
void dlog_stop(void) {
    logging = false;
}
void dlog_flush(void) {}
unsigned dlog_list(struct dlog_view v[DLOG_VIEWS]) {
    (void)v;
    return 0;
}
enum dlog_end dlog_last_end(void) {
    return 0;
}
void dlog_poll(uint32_t t) {
    (void)t;
}
void dlog_stats(struct dlog_stats *s) {
    (void)s;
}
uint64_t dlog_time(uint32_t t) {
    return t;
}
void dlog_dead(uint64_t a, uint32_t b, unsigned c) {
    (void)a;
    (void)b;
    (void)c;
}
bool dlog_read_sector(uint32_t a, uint32_t b, uint8_t *c) {
    (void)a;
    (void)b;
    (void)c;
    return false;
}
bool dlog_item(uint64_t t, unsigned p, uint32_t d, uint32_t v, unsigned f) {
    (void)t;
    (void)p;
    (void)d;
    (void)v;
    (void)f;
    return false;
}
bool dlog_frame(uint64_t t, unsigned f, uint32_t d, uint32_t b, const uint8_t *p, unsigned n) {
    (void)t;
    (void)f;
    (void)d;
    (void)b;
    CHECK(n >= 4 && p[0] == 1);
    logged++;
    return true;
}
static struct decode_tap c = {.proto = DECODE_MODBUS,
                              .running = true,
                              .rate_hz = 1000000,
                              .samples = 20000,
                              .baud = 9600,
                              .fmt = {8, UART_PARITY_EVEN, 1}};
static const char *cmd(const char *arg) {
    char line[128] = "DEC:MODB:DIAG:";
    strcat(line, arg);
    static char buf[513];
    scpi_out_t out = {.buf = buf, .cap = 512};
    scpi_execute(line, strlen(line), &out);
    CHECK(!out.overflow);
    buf[out.len] = 0;
    buf[strcspn(buf, "\r\n")] = 0;
    return buf;
}
static void capture(void) {
    now += 40000;
    c.ready_us = now;
    CHECK(mb_begin(&c));
}
static uint16_t crc(const uint8_t *p, unsigned n) {
    uint16_t x = 65535;
    for (unsigned i = 0; i < n; i++)
        x = modbus_crc(x, p[i]);
    return x;
}
static void send_frame(uint8_t *p, unsigned n, unsigned pos) {
    uint16_t x = crc(p, n);
    p[n] = x;
    p[n + 1] = x >> 8;
    mb_accept(p, n + 2, 0, pos, pos + 999);
}
#define SEND(pos, ...)                                                                                                 \
    do {                                                                                                               \
        uint8_t data[] = {__VA_ARGS__, 0, 0};                                                                          \
        send_frame(data, sizeof data - 2, pos);                                                                        \
    } while (0)
static unsigned last_flags(void) {
    return mb.err[(mb.head + MB_ERRORS - 1) % MB_ERRORS].flags;
}
static void shared(void) {
    struct dec_item items[16];
    uint8_t raw[] = {1, 3, 0, 100, 0, 2, 0, 0, 1, 3, 4, 0, 230, 0, 50, 0, 0};
    uint16_t x = crc(raw, 6), y = crc(raw + 8, 7);
    raw[6] = x;
    raw[7] = x >> 8;
    raw[15] = y;
    raw[16] = y >> 8;
    struct dec_item buf[17];
    uint8_t extra[17] = {0};
    for (unsigned i = 0; i < 17; i++) {
        unsigned t = 5000 + i * 100 + (i >= 8 ? 5100 : 0);
        buf[i] = (struct dec_item){t, t + 99, raw[i], 0};
    }
    struct dec_result r = {.item = buf, .cap = 17, .n = 17};
    modbus_frames_meta(&r, 20000, 10, &c.fmt, 9600, 1, extra);
    CHECK(r.n == 15 && !extra[6] && !extra[14]);
    // Test the side channel independently of DLOG's legacy parity/CRC combination.
    struct dec_item raw_crc[] = {
        {1000, 1099, 1, 0}, {1100, 1199, 3, 0}, {1400, 1499, 0, DEC_F_PARITY}, {1500, 1599, 0, 0}};
    struct dec_result check = {.item = raw_crc, .cap = 4, .n = 4};
    uint8_t meta[4] = {0};
    modbus_frames_meta(&check, 2200, 10, &c.fmt, 9600, 1, meta);
    CHECK(check.n == 3 && meta[2] == (MB_CRC_PARITY | MB_CRC_GAP));
    memcpy(items, buf, r.n * sizeof *buf);
    c.item = items;
    c.raw = 17;
    c.n = r.n;
    c.crc_detail = extra;
    now += 40000;
    c.ready_us = now;
    tap(&c);
    CHECK(mb.frames == 2 && mb.valid == 2 && mb.regs == 2 && mb.pairs == 1 && logged == 2);
    CHECK(mb.dev[0].last == 5100);
    CHECK(mb.reg[0].offset == 100 && mb.reg[0].value == 230 && mb.reg[1].value == 50);
    tap(&c);
    CHECK(mb.frames == 2);
    CHECK(dlog_app_set(false, 0) && fresh);
    items[6].flags |= DEC_F_PARITY;
    extra[6] = MB_CRC_PARITY;
    now += 40000;
    c.ready_us = now;
    tap(&c);
    CHECK(mb.uart == 1 && mb.crc == 0 && mb.pairs == 1 && mb.reg[0].reads == 1);
    items[6].value ^= 1;
    now += 40000;
    c.ready_us = now;
    tap(&c);
    CHECK(mb.uart == 2 && mb.crc == 1 && mb.pairs == 1);
    c.overflow = true;
    now += 40000;
    c.ready_us = now;
    tap(&c);
    CHECK(last_flags() == MB_OVERFLOW && mb.frames == 6);
    c.overflow = false;
    c.item = NULL;
    c.crc_detail = NULL;
}
static void transactions(void) {
    cmd("BASE");
    capture();
    SEND(100, 1, 3, 0, 100, 0, 2);
    SEND(6000, 1, 3, 4, 0, 229, 0, 50);
    CHECK(mb.reg[0].changes == 1 && mb.reg[0].base == 230 && mb.reg[1].changes == 0);
    SEND(10000, 1, 3, 0, 100, 0, 2);
    mb_end();
    capture();
    SEND(100, 1, 3, 4, 0, 1, 0, 2);
    CHECK(mb.reg[0].value == 229 && mb.pairs == 2);
    SEND(2000, 1, 4, 0, 100, 0, 1);
    SEND(8000, 1, 4, 2, 0, 42);
    CHECK(mb.reg[2].input && mb.reg[2].value == 42);
    SEND(11000, 1, 6, 0, 100, 0, 7);
    SEND(15000, 1, 6, 0, 100, 0, 7);
    CHECK(mb.reg[0].source == '?' && mb.reg[0].value == 229 && mb.pairs == 3);
    capture();
    SEND(0, 1, 16, 0, 100, 0, 1, 2, 0, 9);
    CHECK(mb.reg[0].source == 'W');
    SEND(5000, 1, 16, 0, 100, 0, 1);
    CHECK(mb.reg[0].source == 'A' && mb.reg[0].write == 9 && mb.reg[0].value == 229);
    SEND(8000, 1, 23, 0, 101, 0, 1, 0, 100, 0, 1, 2, 0, 11);
    SEND(15000, 1, 23, 2, 0, 77);
    CHECK(mb.reg[0].write == 11 && mb.reg[1].value == 77);
    capture();
    SEND(0, 1, 3, 0, 100, 0, 1);
    SEND(6000, 1, 131, 2);
    CHECK(mb.exceptions == 1 && mb.err[mb.head - 1].offset == 100);
    SEND(8000, 0, 6, 0, 100, 0, 1);
    SEND(10000, 248, 3, 0, 1, 0, 1);
    SEND(12000, 247, 3, 255, 255, 0, 2);
    CHECK(mb.devices == 1 && last_flags() == MB_LENGTH);
    SEND(14000, 247, 3, 255, 255, 0, 1);
    SEND(16000, 247, 3, 2, 0, 8);
    CHECK(mb.devices == 2 && mb.reg[3].offset == 65535);
    CHECK(!strcmp(cmd("LIST?"), "1,247"));
    CHECK(strstr(cmd("MAP? 1,HOLD,0,8"), "1,0,100,229,230,229,230,2,1,"));
    CHECK(!strcmp(cmd("MAP? 1,INPUT,1,8"), "NONE"));
    CHECK(strstr(cmd("TIM? 1"), "6,"));
    CHECK(!strcmp(cmd("STAT?"), "RUN"));
    CHECK(scpi_error_pop() == 0);
}
static uint8_t fb[GFX_FRAME_BYTES];
static const char *out_dir;
static unsigned most, leans;
static unsigned entries(void) {  // as frame.c counts them: runs of one value, at most 255 pixels
    unsigned n = 0, len = 0, prev = 256;
    for (int y = 0; y < GFX_H; y++)
        for (int x = 0; x < GFX_W; x++) {
            unsigned v = gfx_get(x, y);
            if (v != prev || len == 255) n++, len = 0, prev = v;
            len++;
        }
    return n;
}
// The page as it is: drawing changes nothing, every band equals the whole frame, and it fits the V12 FPGA's store
static void paint(void) {
    static unsigned shots;
    struct mb_stats before = mb;
    gfx_init(fb);
    mb_draw();
    CHECK(!memcmp(&before, &mb, sizeof mb));
    unsigned n = entries();
    if (n > FRAME_ENTRIES_MAX) {  // goes out lean, as frame.c does it
        gfx_lean = true;
        gfx_init(fb);
        mb_draw();
        leans++;
        printf("page %u: %u entries, lean %u\n", shots, n, entries());
        n = entries();
    }
    if (n > most) most = n;
    CHECK(n <= FRAME_ENTRIES_MAX);
    static uint8_t band[FRAME_BAND_ROWS * GFX_W / 2];
    for (int y = 0; y < GFX_H; y += FRAME_BAND_ROWS) {
        gfx_band(band, y, FRAME_BAND_ROWS);
        mb_draw();
        CHECK(!memcmp(band, fb + y * GFX_W / 2, sizeof band));
    }
    gfx_init(fb);
    mb_draw();
    if (out_dir) {
        char name[300];
        snprintf(name, sizeof name, "%s/mb%02u.ppm", out_dir, shots);
        FILE *f = fopen(name, "wb");
        CHECK(f);
        fprintf(f, "P6 320 240 255\n");
        for (int y = 0; y < GFX_H; y++)
            for (int x = 0; x < GFX_W; x++) {
                uint16_t c = gfx_rgb565(gfx_get(x, y));
                fputc((c >> 11) << 3, f), fputc((c >> 5 & 63) << 2, f), fputc((c & 31) << 3, f);
            }
        fclose(f);
    }
    gfx_lean = false;
    shots++;
}
static void draw(int key) {
    mb_key(key);
    paint();
}
// Every page with full tables and large counts
static void crowded(void) {
    static struct mb_stats kept;
    kept = mb;
    mb.frames = 1234567, mb.valid = 1230000, mb.crc = 4567, mb.pairs = 600000, mb.uart = 321, mb.cut = 9876;
    mb.exceptions = 777, mb.active = 7384000000ULL;
    mb.devices = MB_DEVS, mb.regs = MB_REGS, mb.errors = MB_ERRORS, mb.recent_count = MB_FRAMES, mb.baseline = true;
    for (unsigned i = 0; i < MB_DEVS; i++) {
        struct mb_device *d = mb.dev + i;
        *d = (struct mb_device){.id = (uint8_t)(i * 15 + 1), .frames = 98765 - i, .valid = 98000, .crc = i % 3 ? 0 : 765, .checked = 98765,
             .exceptions = i % 4 ? 0 : 42, .requests = 49000, .replies = 48900, .uncertain = 12, .pairs = 48000,
             .sum = 48000ULL * 12340, .min = 3740, .max = 104570, .last = 12850, .first = 1439, .seen = 7383822};
    }
    for (unsigned i = 0; i < MB_REGS; i++)
        mb.reg[i] = (struct mb_reg){.id = 208, .offset = (uint16_t)(40000 + i), .value = (uint16_t)(60000 + i), .prev = 58888, .min = 1000,
            .max = 65000, .base = 60001, .baseline = i % 5 != 0, .reads = 48000, .changes = 12345, .changed = 7383000,
            .time = 7383822000ULL, .source = 'R', .write_source = 'A', .write = 60000};
    for (unsigned i = 0; i < MB_ERRORS; i++)
        mb.err[i] = (struct mb_event){.ms = 7383000 + i, .flags = i % 2 ? MB_CRC : MB_EXCEPTION, .got = 0xBEEF, .calc = 0xCAFE,
            .offset = 40000, .qty = 8, .len = 21, .data = {208, i % 2 ? 3 : 131, 2, 0xA0, 0xBE, 0xEF, 0x88, 0x99}};
    for (unsigned i = 0; i < MB_FRAMES; i++) mb.recent[i] = mb.err[i];
    mb.dev[1].id = 208;  // the device of those frames and registers
    mb_open();
    paint();
    static const int keys[] = {KEY_DOWN, KEY_F1, KEY_F1, KEY_F1, KEY_BACK, KEY_BACK, KEY_F4,   // device, its frames, one frame
                               KEY_F2, KEY_F1, KEY_BACK, KEY_F3, KEY_F3, KEY_BACK,              // errors, one, frozen
                               KEY_F3, KEY_RIGHT, KEY_F2, KEY_F1, KEY_BACK, KEY_BACK};          // registers, one
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) draw(keys[i]);
    draw(KEY_F3);
    draw(KEY_F1);
    mb.reg[0].base = (uint16_t)(mb.reg[0].value + 1);
    draw(KEY_F1);  // Set all: a new baseline
    CHECK(mb.reg[0].base == mb.reg[0].value);
    draw(KEY_BACK);
    draw(KEY_BACK);
    draw(KEY_F4);  // New session?
    draw(KEY_F4);  // F4 there cancels
    CHECK(mb.devices == MB_DEVS);
    draw(KEY_F2);
    draw(KEY_F4);  // Clear errors?
    draw(KEY_F4);
    CHECK(mb.errors == MB_ERRORS);
    draw(KEY_BACK);
    CHECK(!mb_visible);
    mb = kept;
}
int main(int argc, char **argv) {
    scpi_init("test", "0");
    mb_register();
    dlog_app_init();
    cmd("STAT 1");
    mb_poll(true);
    CHECK(mb_active() && fresh && dlog_app_set(true, 0));
    shared();
    transactions();
    // Every query's whole reply after transactions()
    static const char *const replies[][2] = {
        {"SUMM?", "25,21,1,2,1,0,2,7"},
        {"LIST?", "1,247"},
        {"DEV? 1", "1,20,18,1,20,1,7,9,2,25,306"},
        {"DEV? 247", "247,2,2,0,2,0,1,1,0,314,316"},
        {"TIM? 1", "6,4000,5000,6000,5000"},
        {"ERR? 0,8", "312,64,8,47568,47568,0,0,247,3,255,255,0,2,208,185;310,64,8,41921,41921,0,0,248,3,0,1,0,1,193,163;306,128,5,61888,61888,100,1,1,131,2,192,241,0,0,0;160,512,0,0,0,0,0,0,0,0,0,0,0,0,0;105,9,8,54404,54405,0,0,1,3,0,100,0,2,132,212;65,8,8,54405,54405,0,0,1,3,0,100,0,2,133,212"},
        {"MAP? 1,HOLD,0,8", "1,0,100,229,230,229,230,2,1,186000,A,11,230,A;1,0,101,77,50,50,77,3,1,275000,R,0,50,-"},
        {"MAP? 1,INPUT,0,8", "1,1,100,42,42,42,42,1,0,228000,R,0,NA,-"},
        {"MAP? 247,HOLD,0,8", "247,0,65535,8,8,8,8,1,0,316000,R,0,NA,-"},
    };
    for (unsigned i = 0; i < sizeof replies / sizeof *replies; i++) CHECK(!strcmp(cmd(replies[i][0]), replies[i][1]));
    if (argc > 1) out_dir = argv[1];
    crowded();
    mb_open();
    paint();
    draw(KEY_F1);
    draw(KEY_F4);
    draw(KEY_BACK);
    draw(KEY_RIGHT);
    draw(KEY_BACK);
    draw(KEY_F2);
    draw(KEY_F3);
    draw(KEY_F1);
    draw(KEY_BACK);
    draw(KEY_BACK);
    draw(KEY_F3);
    draw(KEY_F1);
    draw(KEY_BACK);
    draw(KEY_BACK);
    draw(KEY_BACK);
    draw(KEY_BACK);
    CHECK(!mb_visible && mb_active());
    cmd("HOLD 1");
    CHECK(!fresh && !mb_active());
    cmd("HOLD 0");
    mb_poll(true);
    run = false;
    mb_poll(true);
    CHECK(mb.state == MB_WAIT);
    run = true;
    mb_poll(true);
    CHECK(mb.state == MB_RUN);
    rate = 19200;
    mb_poll(true);
    CHECK(mb.state == MB_CONFIG);
    cmd("RES");
    mb_poll(true);
    capture();
    for (unsigned i = 0; i < MB_REGS + 2; i++)
        SEND(0, 1, 6, 0, i, 0, 1);
    CHECK(mb.mapfull == 2 && mb.regs == MB_REGS);
    for (unsigned i = 2; i <= 20; i++)
        SEND(0, i, 3, 0, 0, 0, 1);
    CHECK(mb.devfull == 4 && mb.devices == MB_DEVS);
    for (unsigned i = 0; i < 45; i++)
        mb_accept((uint8_t[]){1, 3}, 2, MB_CUT, 0, 1);
    CHECK(mb.errors == MB_ERRORS && mb.cut == 45 && !mb.crc);
    CHECK(!strcmp(cmd("STAT?"), "RUN"));
    cmd("STAT 0");
    CHECK(!fresh);
    cmd("STAT 1");
    mb_poll(true);
    capture();
    SEND(0, 1, 3, 0, 0, 0, 2);
    SEND(3000, 1, 3, 2, 0, 3); // uncorrelated byte count
    CHECK(!mb.pairs && !mb.regs);
    SEND(6000, 1, 3, 0, 0, 0, 2);
    SEND(9000, 1, 3, 4, 0, 1); // malformed length
    CHECK(last_flags() == MB_LENGTH && !mb.regs);
    SEND(10000, 1, 3, 0, 0, 0, 2);
    mb_accept((uint8_t[]){1, 3}, 2, MB_SHORT | MB_FRAME, 11000, 11200);
    SEND(14000, 1, 3, 4, 0, 1, 0, 2);
    CHECK(!mb.uart && !mb.pairs);
    SEND(17000, 1, 65, 13, 14);
    CHECK(dlog_app_set(true, 0));
    cmd("STAT 0");
    CHECK(fresh);
    CHECK(dlog_app_set(false, 0) && !fresh);
    CHECK(!strcmp(cmd("SHOW?"), "0"));
    cmd("SHOW 1");
    CHECK(mb_visible);
    draw(KEY_F4);  // New session, confirmed
    draw(KEY_F1);
    CHECK(mb.state == MB_WAIT && !mb.frames && !mb.devices);
    draw(KEY_BACK);
    CHECK(!mb_visible);
    cmd("STAT 0");
    cmd("TYPE 2");
    CHECK(scpi_error_pop() == -222);
    cmd("ERR? 0,9");
    CHECK(scpi_error_pop() == -222);
    CHECK(!strcmp(cmd("STAT?"), "STOPPED"));
    printf("Modbus diagnostics passed, stats %zu bytes, at most %u frame entries, %u lean\n", sizeof mb, most, leans);
}
