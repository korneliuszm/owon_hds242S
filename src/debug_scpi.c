#include "debug_scpi.h"

#include <stdbool.h>
#include <string.h>

#include "battery.h"
#include "board.h"
#include "boardmap.h"
#include "dataflash.h"
#include "deepread.h"
#include "dflash_etest.h"
#include "fault.h"
#include "fpga.h"
#include "fpga_bench_scpi.h"
#include "gd32f303.h"
#include "gen.h"
#include "hot.h"
#include "ilv.h"
#include "keyev.h"
#include "log.h"
#include "meterfmt.h"
#include "modes.h"
#include "scope.h"
#include "scope_hw.h"
#include "scpi.h"
#include "scrpng.h"
#include "settings.h"
#include "shots.h"
#include "ui/gfx.h"
#include "res.h"
#include "scheme.h"

// Replies are built in the start of the record buffer; the meter's trend may occupy its end (modes.c).
#define BUF_CAP DEEP_REPLY_CAP
_Static_assert(sizeof(struct meter_trend) + 8U + BUF_CAP <= DEEP_LEN, "debug replies would overwrite the trend");

static const volatile void *status_p;
static size_t status_len;
static volatile uint32_t *inject;

// Decimal or 0x hex, whole token
SLOW static bool parse_u32(const char *tok, uint32_t *v) {
    unsigned base = 10;
    if (tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) {
        base = 16;
        tok += 2;
    }
    if (!*tok) return false;
    uint32_t r = 0;
    for (; *tok; tok++) {
        unsigned d = *tok >= '0' && *tok <= '9'   ? (unsigned)(*tok - '0')
                     : *tok >= 'a' && *tok <= 'f' ? (unsigned)(*tok - 'a' + 10)
                     : *tok >= 'A' && *tok <= 'F' ? (unsigned)(*tok - 'A' + 10)
                                                  : 99U;
        if (d >= base || r > (0xFFFFFFFFU - d) / base) return false;
        r = r * base + d;
    }
    *v = r;
    return true;
}

// --- :KEY <n>[,<ms>] and :SYSTem:KEY <name>[,<ms>]: a press of a key (1-18, keys.h, or its name: keyev.h) held ms
// (default 100, 30-10000) through the real key path, so holds (1 s) and auto-repeat (arrows, 0.4 s) can be tested.
// The value is main.c's inject word: key in the low byte, ms above it (0 = default), as the SWD write to it.

SLOW static int s_key(const scpi_req_t *req) {
    char tok[12];
    const char *p = req->params;
    uint32_t k, ms = 0;
    if (!scpi_param_next(&p, tok, sizeof tok)) return SCPI_ERR_MISSING_PARAM;
    k = (uint32_t)keyev_by_name(tok);
    if (!k && !parse_u32(tok, &k)) return SCPI_ERR_ILLEGAL_VALUE;
    if (k < 1U || k > KEYEV_KEYS) return SCPI_ERR_ILLEGAL_VALUE;
    if (scpi_param_next(&p, tok, sizeof tok) && (!parse_u32(tok, &ms) || ms < KEYEV_INJECT_MIN_MS || ms > KEYEV_INJECT_MAX_MS)) {
        return SCPI_ERR_ILLEGAL_VALUE;
    }
    if (*inject) return SCPI_ERR_EXEC;  // the previous press hasn't been taken yet
    *inject = k | ms << 8;
    return SCPI_OK;
}

// --- :DEBug:STATus?: main.c's status block as an IEEE block (tools/host/oscm.py decodes it) ---

SLOW static int q_status(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    char head[8];
    size_t n = 0, len = status_len;
    head[n++] = '#';
    head[n++] = '3';
    head[n++] = (char)('0' + len / 100U % 10U);
    head[n++] = (char)('0' + len / 10U % 10U);
    head[n++] = (char)('0' + len % 10U);
    scpi_out_bytes(out, head, n);
    scpi_out_bytes(out, (const void *)status_p, len);  // a snapshot: the block keeps changing
    return SCPI_OK;
}

// --- :DEBug:LOG?: the log lines waiting, then "LOG END <bytes> <dropped lines>" as over the UART ---------------

SLOW static int q_log(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    char *b = (char *)deep_buffer();
    uint32_t lost;
    size_t n = log_take(b, BUF_CAP - 40U, &lost);
    scpi_out_t t = {.buf = b + n, .cap = 40U};
    scpi_out_str(&t, "LOG END ");
    scpi_out_int(&t, (long)n);
    scpi_out_str(&t, " ");
    scpi_out_int(&t, (long)lost);
    out->ext = (const uint8_t *)b;
    out->ext_len = n + t.len;
    return SCPI_OK;
}

// --- DISP:DATA?: the composed screen as a BMP block or a raw PNG (scrpng.c) ---------------------------------------------
// FPGA read-back as stock's screenshot (fpga-registers.md): A5 = 1, then per block of 6 rows the pixel address into A1/A2,
// A0 = 1, wait for A4, 1920 reads of A3, here handed to the PNG writer; one block per USB refill, read in main context.
// The same read-back serves the Save key (shots.c).

#define SHOT_BLOCK 1920U

bool debug_screen_busy(void) { return scrpng_active(); }

static uint32_t sc_wait_us, sc_blocks;  // time the read-back waited for A4, logged at its end

static void sc_begin(void) {
    sc_wait_us = sc_blocks = 0;
    fpga_write(0xA5, 1);  // between frames: frame_send() returns only after a whole frame
}

// A4 still shows the previous block for a moment: polled at once, the old pixels came back (2026-11-30)
static bool sc_trigger(unsigned block) {
    uint32_t addr = block * SHOT_BLOCK, t0 = board_millis(), u0 = df_now_us();
    fpga_write(0xA1, (uint16_t)addr);
    fpga_write(0xA2, (uint16_t)(addr >> 16));
    fpga_write(0xA0, 1);
    for (unsigned i = 0; fpga_read(0xA4) != 0 && ++i < 5000U;) {
    }
    while (fpga_read(0xA4) == 0) {
        if (board_millis() - t0 > 50U) return false;
    }
    sc_wait_us += df_now_us() - u0;
    sc_blocks++;
    return true;
}

FAST static void sc_pixels(uint16_t *px, unsigned n) {
    for (unsigned i = 0; i < n; i++) px[i] = fpga_read(0xA3);
}

static void sc_end(void) {
    fpga_write(0xA5, 0);
    log_printf("screen read: %lu blocks, %lu ms waiting for the FPGA", (unsigned long)sc_blocks,
               (unsigned long)(sc_wait_us / 1000U));
}

const struct scrpng_hw debug_screen_hw = {sc_begin, sc_trigger, sc_pixels, sc_end};

static size_t screen_more(const uint8_t *rest, size_t rest_n, const uint8_t **next) {
    if (!next) {  // the reply was dropped
        scrpng_stop();
        return 0;
    }
    if (!scrpng_active()) return rest_n;
    uint8_t *b = (uint8_t *)deep_buffer(), *p;
    size_t n;
    if (rest_n) memmove(b, rest, rest_n);
    enum scrpng_r r = scrpng_step(board_millis(), rest_n, &p, &n);
    if (r != SCRPNG_PIECE && r != SCRPNG_LAST) {  // the FPGA did not answer in time: the file ends short
        scrpng_stop();
        return rest_n;
    }
    *next = b;
    return rest_n + n;
}

// DISP:DATA? the composed screen as OpenOSC sends it, a 4-bit BMP in a definite block (zoyi_gui); DISP:DATA? PNG the same
// screen as our PNG (2-10 KB, so cheap over BLE), raw: its length is not known before the end (it ends at IEND)
static int q_screen(const scpi_req_t *req, scpi_out_t *out) {
    static const char *const formats[] = {"BMP", "PNG", NULL};
    int f = req->params[0] ? scpi_param_choice(req->params, formats) : 0;
    if (f < 0) return SCPI_ERR_ILLEGAL_VALUE;
    if (!res_readback_may_start()) return SCPI_ERR_EXEC;  // a save or another read-back owns the record buffer
    if (f == 0) scrpng_start_bmp(&debug_screen_hw, (uint8_t *)deep_buffer(), scheme_palette, modes_palette_cd(), board_millis());
    else scrpng_start(&debug_screen_hw, (uint8_t *)deep_buffer(), scheme_palette, modes_palette_cd(), board_millis());
    uint8_t *p;
    size_t n;
    enum scrpng_r r;
    while ((r = scrpng_step(board_millis(), 0, &p, &n)) == SCRPNG_WAIT) board_watchdog_feed();  // the settle time, 100 ms
    if (r != SCRPNG_PIECE && r != SCRPNG_LAST) {
        scrpng_stop();
        return SCPI_ERR_EXEC;
    }
    if (f == 0) {
        scpi_out_str(out, "#5");  // 38518: five digits
        scpi_out_int(out, (long)SCRBMP_BYTES);
    } else {
        out->raw = true;
    }
    out->ext = p;
    out->ext_len = n;
    if (r == SCRPNG_PIECE) out->more = screen_more;
    return SCPI_OK;
}
_Static_assert(SCRBMP_BYTES >= 10000U && SCRBMP_BYTES < 100000U, "the block's length has five digits");

// --- :DEBug:FPGA <reg>,<value> and :DEBug:FPGA? <reg> --------------------------------------------------------
// Reads any register. Writes refuse those that can hurt the unit or upset our own state:
// input relays/attenuator (2A, 7F, AE), U15's power (AA), generator output (90, B8), panel driver (FC; FD on the 1 MB board),
// the screenshot's read-back (A0-A5); the backlight (AD) only up to stock's 1000.

static bool write_allowed(uint32_t reg, uint32_t v) {
    // Ours (gateware-registers.md): reload, the lock, our reset, the ADC clock and phase, the generator's 0 V code, the
    // front end's lines, the panel's reset. The ADC phase, edges and positions only through :DEBug:ADC (fpga_bench.c), which gives them back
    if (scope_hw == &scope_hw_fh && ((reg >= 0x0BU && reg <= 0x0EU) || reg == 0x50U || reg == 0x53U || reg == 0x57U ||
                                     (reg >= 0x60U && reg <= 0x63U) || reg == 0xF8U)) return false;
#if BENCH_E6
    if (reg == 0xB8U) return v <= 1U;  // bench build only: E6 alone, for gateware-bench.md's E6 test
#endif
    switch (reg) {
        case 0x2A: case 0x7F: case 0xAE: case 0xAA: case 0x90: case 0xB8: case 0xFC: return false;
        case 0xFD: case 0xFE: return !boardmap()->is_1m;  // there the panel driver and its 32-bit writes' high half
        case 0xAD: return v <= 1000U;
        default: return reg < 0xA0U || reg > 0xA5U;
    }
}

SLOW static int s_fpga(const scpi_req_t *req) {
    const char *p = req->params;
    char tok[16];
    uint32_t reg, v;
    if (!scpi_param_next(&p, tok, sizeof tok) || !parse_u32(tok, &reg)) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_next(&p, tok, sizeof tok) || !parse_u32(tok, &v)) return SCPI_ERR_MISSING_PARAM;
    if (reg > 0xFFU || v > 0xFFFFU || !write_allowed(reg, v)) return SCPI_ERR_ILLEGAL_VALUE;
    log_printf("fpga %02lX = %04lX over USB", reg, v);
    fpga_write((uint8_t)reg, (uint16_t)v);
    return SCPI_OK;
}

SLOW static int q_fpga(const scpi_req_t *req, scpi_out_t *out) {
    uint32_t reg;
    if (!parse_u32(req->params, &reg)) return SCPI_ERR_MISSING_PARAM;
    if (reg > 0xFFU) return SCPI_ERR_ILLEGAL_VALUE;
    scpi_out_int(out, fpga_read((uint8_t)reg));
    return SCPI_OK;
}

// The screen's window into the record as the scope backend gives it (stock's 1C-26 are write-only): start,shift,
// step,columns,len,roll, then the capture's pre, post, fine delay 24 and the trigger's record sample in tenths
SLOW static int q_window(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct scope_window w;
    scope_window(&w);
    const long v[] = {w.start, w.shift, (long)w.step, (long)w.columns, (long)w.len, w.roll, (long)w.pre, (long)w.post,
                      w.comp, (long)(w.trig * 10.0)};
    for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++) {
        if (i) scpi_out_str(out, ",");
        scpi_out_int(out, v[i]);
    }
    return SCPI_OK;
}

// The sine past the generator's 10 MHz limit, for finding where the DDS and the scope's input stop following it:
// not in the menus, not saved, gone at power-up; any normal frequency or shape change ends it
SLOW static int s_gen_freq(const scpi_req_t *req) {
    double hz;
    if (!scpi_param_number(req->params, &hz, NULL)) return SCPI_ERR_DATA_TYPE;
    log_printf("debug: generator sine %lu Hz", (unsigned long)hz);
    return gen_debug_freq(hz) ? SCPI_OK : SCPI_ERR_ILLEGAL_VALUE;
}

static int q_gen_freq(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, (long)(gen_debug_freq_now() + 0.5));  // 0: no override
    return SCPI_OK;
}

// --- :DEBug:ILV <range>,<db3>,<d5a>: the interleave trims (ilv.h) of CH1 range 0-9 (10 mV-10 V),
// :DEBug:ILV:D0 <n>, :DEBug:ILV:CLEar. Applied at once, kept with the settings.

static int ilv_set(const struct ilv_cal *c) {
    log_printf("debug: interleave trims set over the link");
    return scope_set_ilv(c) ? SCPI_OK : SCPI_ERR_ILLEGAL_VALUE;
}

SLOW static int s_ilv(const scpi_req_t *req) {
    const char *p = req->params;
    char tok[16];
    long v[3];
    for (unsigned i = 0; i < 3; i++) {
        if (!scpi_param_next(&p, tok, sizeof tok) || !scpi_param_long(tok, &v[i])) return SCPI_ERR_MISSING_PARAM;
    }
    if (v[0] < 0 || v[0] >= ILV_RANGES || v[1] < -127 || v[1] > 127 || v[2] < -127 || v[2] > 127) {
        return SCPI_ERR_ILLEGAL_VALUE;
    }
    struct ilv_cal c = *scope_ilv();
    c.r[v[0]].db3 = (int8_t)v[1];
    c.r[v[0]].d5a = (int8_t)v[2];
    return ilv_set(&c);
}

SLOW static int q_ilv(const scpi_req_t *req, scpi_out_t *out) {
    long r;
    if (!scpi_param_long(req->params, &r)) return SCPI_ERR_MISSING_PARAM;
    if (r < 0 || r >= ILV_RANGES) return SCPI_ERR_ILLEGAL_VALUE;
    const struct ilv_trim *t = &scope_ilv()->r[r];
    scpi_out_int(out, t->db3);
    scpi_out_str(out, ",");
    scpi_out_int(out, t->d5a);
    return SCPI_OK;
}

SLOW static int s_ilv_d0(const scpi_req_t *req) {
    long d;
    if (!scpi_param_long(req->params, &d)) return SCPI_ERR_MISSING_PARAM;
    if (d < -127 || d > 127) return SCPI_ERR_ILLEGAL_VALUE;
    struct ilv_cal c = *scope_ilv();
    c.d0 = (int8_t)d;
    return ilv_set(&c);
}

static int q_ilv_d0(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, scope_ilv()->d0);
    return SCPI_OK;
}

static int s_ilv_clear(const scpi_req_t *req) {
    (void)req;
    struct ilv_cal c;
    memset(&c, 0, sizeof c);
    return ilv_set(&c);
}

// --- :DEBug:DFLASH?: the data flash and where the settings are (dflash_report.c) ---

static int q_dflash(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    char *text = (char *)deep_buffer();  // built there like :DEBug:LOG?, copied into the reply
    settings_dflash_report(text, 512);
    scpi_out_str(out, text);
    return SCPI_OK;
}

// :DEBug:DFLASH:ETEST starts the erase soak on the spare sector (dflash_etest.c); ETEST? is its result so far
static int s_etest(const scpi_req_t *req) {
    (void)req;
    return dflash_etest_start() ? SCPI_OK : SCPI_ERR_EXEC;
}

static int q_etest(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    char text[ETEST_REPORT_MIN];
    dflash_etest_report(text, sizeof text);
    scpi_out_str(out, text);
    return SCPI_OK;
}

// :DEBug:PC3?: PC3's average, "<counts>,<mV>" (mV on a 3.3 V VDDA): a board temperature, raw (battery.h)
SLOW static int q_pc3(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    int c = battery_pc3_raw();
    if (c < 0) return SCPI_ERR_EXEC;
    scpi_out_int(out, c);
    scpi_out_str(out, ",");
    scpi_out_int(out, (c * 3300 + 2047) / 4095);
    return SCPI_OK;
}

// :DEBug:TEMPerature?: the MCU's own sensor, "<degC>,<counts>" (battery.h: typical constants, so only differences count)
SLOW static int q_temp(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    uint32_t sum = battery_mcu_sum();
    if (!sum) return SCPI_ERR_EXEC;
    int t = battery_mcu_tenths(sum), a = t < 0 ? -t : t;
    if (t < 0) scpi_out_str(out, "-");
    scpi_out_int(out, a / 10);
    scpi_out_str(out, ".");
    scpi_out_int(out, a % 10);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)((sum + BATTERY_AVG_N / 2) / BATTERY_AVG_N));
    return SCPI_OK;
}

// :DEBug:CHIP?: what the MCU says it is, "<flash KB>,<SRAM KB>,<DBG_ID, hex>,<0 or 1>" (the words at 0x1FFFF7E0 and
// 0xE0042000). The last: a probe has enabled debugging since power-on (DHCSR C_DEBUGEN,
// which only power-on clears), as some chips show DBG_ID to the CPU only then
SLOW static int q_chip(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    uint32_t memory = *(const volatile uint32_t *)0x1FFFF7E0U, id = *(const volatile uint32_t *)0xE0042000U;
    char hex[] = ",0x00000000,";
    for (int i = 0; i < 8; i++) hex[10 - i] = "0123456789ABCDEF"[id >> 4 * i & 15U];
    scpi_out_int(out, (long)(memory & 0xFFFFU));
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)(memory >> 16));
    scpi_out_str(out, hex);
    scpi_out_int(out, (CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) != 0);
    return SCPI_OK;
}

// :DEBug:FAULT: an undefined instruction, to check the fault screen (the scope powers off about 19 s later)
static int s_fault(const scpi_req_t *req) {
    (void)req;
    fault_trigger();
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {
    {":DEBug:FAULT", s_fault, NULL, NULL},
    {":KEY", s_key, NULL, NULL},
    {":SYSTem:KEY", s_key, NULL, NULL},
    {":DEBug:STATus", NULL, q_status, NULL},
    {":DEBug:LOG", NULL, q_log, NULL},
    {":DISPlay:DATA", NULL, q_screen, NULL},
    {":DEBug:DFLASH:ETEST", s_etest, q_etest, NULL},
    {":DEBug:DFLASH", NULL, q_dflash, NULL},
    FPGA_BENCH_SCPI_CMDS,
    {":DEBug:FPGA", s_fpga, q_fpga, NULL},
    {":DEBug:WINDow", NULL, q_window, NULL},
    {":DEBug:GEN:FREQuency", s_gen_freq, q_gen_freq, NULL},
    {":DEBug:ILV:D0", s_ilv_d0, q_ilv_d0, NULL},
    {":DEBug:ILV:CLEar", s_ilv_clear, NULL, NULL},
    {":DEBug:ILV", s_ilv, q_ilv, NULL},
    {":DEBug:PC3", NULL, q_pc3, NULL},
    {":DEBug:CHIP", NULL, q_chip, NULL},
    {":DEBug:TEMPerature", NULL, q_temp, NULL},
};

void debug_scpi_register(const volatile void *status, size_t len, volatile uint32_t *inject_key) {
    status_p = status;
    status_len = len;
    inject = inject_key;
    SCPI_REGISTER(cmds);
}
