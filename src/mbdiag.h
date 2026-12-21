// Passive Modbus RTU diagnostics. All data owned by the main loop, no flash writes.
#ifndef MBDIAG_H
#define MBDIAG_H
#include "decode_scpi.h"

#define MB_DEVS 16
#define MB_REGS 128
#define MB_ERRORS 32
#define MB_FRAMES 16
enum mb_state { MB_OFF, MB_RUN, MB_HOLD, MB_WAIT, MB_CONFIG, MB_STOPPED };
enum mb_error {
    MB_CRC = 1,
    MB_CUT = 2,
    MB_FRAME = 4,
    MB_PAR = 8,
    MB_GAP = 16,
    MB_SHORT = 32,
    MB_LENGTH = 64,
    MB_EXCEPTION = 128,
    MB_UNKNOWN = 256,
    MB_OVERFLOW = 512
};
struct mb_device {
    uint64_t sum;
    unsigned first, seen, frames, valid, crc, checked, exceptions, requests, replies, uncertain;
    unsigned pairs, min, max, last, hist[6], fc[11], ex[10];
    uint8_t id;
};
struct mb_reg {
    uint64_t time;
    unsigned changed, reads, changes;
    uint16_t offset, value, prev, min, max, base, write;
    uint8_t id, input, baseline, source, write_source;
};
struct mb_event {
    unsigned ms;
    uint16_t flags, got, calc, offset, qty;
    uint8_t len, data[8];
};
struct mb_stats {
    struct mb_device dev[MB_DEVS];
    struct mb_reg reg[MB_REGS];
    struct mb_event err[MB_ERRORS], recent[MB_FRAMES];
    uint64_t active, observed, longest, last_end; // active session time in microseconds
    unsigned captures, gaps, lost, overflow, frames, valid, checked, crc, uart, gap, cut, short_frame, length,
        exceptions, pairs, devfull, mapfull, baud;
    unsigned devices, regs, errors, head, recent_head, recent_count;
    enum mb_state state;
    bool baseline;
};
struct mb_options {
    unsigned id, fc, input, format, reference, changed;
};
extern struct mb_stats mb;
extern struct mb_options mb_opt;
extern const uint8_t mb_codes[11];
extern const char *const mb_states[];
const char *mb_exception(unsigned code);
void mb_baseline(void);
void mb_reset(void);
void mb_tick(uint32_t now, bool active);
int mb_coverage(void); // tenths of a percent, -1 if unavailable
bool mb_begin(const struct decode_tap *c);
void mb_accept(const uint8_t *p, unsigned n, unsigned flags, unsigned start, unsigned end);
void mb_end(unsigned lost);
bool mb_active(void);
bool mb_start(void);
void mb_set(enum mb_state state);
void mb_poll(bool scope);
void mb_register(void);
extern bool mb_visible;
void mb_open(void);
void mb_home(void);
void mb_key(int key);
void mb_draw(void);
#endif
