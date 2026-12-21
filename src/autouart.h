#ifndef AUTOUART_H
#define AUTOUART_H
#include "decode/decode.h"
#define AU_KEEP 5
struct au_match {
    struct uart_fmt fmt;
    struct uart_trial_stats stats;
    unsigned baud, measured;
    bool inv, custom;
    uint8_t score;
};
struct au_result {
    struct au_match best[AU_KEEP];
    struct dig_level level;
    float fs;
    unsigned count;
    bool multiple, limited;
    const char *reason;
};
struct au_rate {
    float fit;
    unsigned baud, measured;
    bool custom;
};
struct au_work {
    uint8_t bits[2][1000];
    uint16_t gaps[512];
    struct au_rate rates[8];
    unsigned n, edges, ng, nr, seed, trial;
    bool deep;
};
// Consumes the full record synchronously. No borrowed pointers survive au_begin.
// Run au_step until false, then inspect result.count or result.reason.
void au_begin(struct au_work *, struct au_result *, const int8_t *, unsigned, float, bool);
bool au_step(struct au_work *, struct au_result *);
#endif
