// What the source sends, without hardware (tests/test_i2c_source.c): a script, and the levels and times it stands for.
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef PATTERN_H
#define PATTERN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PAT_CLK_HZ 102000000U  // the PIO's clock: a whole number of clocks a bit at 10k, 100k, 400k, 1M and 3.4M
#define PAT_MIN_CLOCKS 3U      // the PIO program's shortest step
#define PAT_SPIKE_CLOCKS 3U    // 29.4 ns
#define PAT_SPEED_MIN 10000U
#define PAT_SPEED_MAX 3400000U
#define PAT_SPEED_OD_MAX 100000U  // open drain: the internal pull-ups are too weak for more
#define PAT_PAUSE_US_MAX 100000U
#define PAT_STRETCH_US_MAX 10000U
#define PAT_ITEMS 64U  // with the limits above a transaction and its pause end within 0.9 s, and so does `stop`
#define PAT_WORDS 2600U
#define PAT_TEXT 512U  // the longest text of a script, with its 0

// A step: SCL's level in bit 0, SDA's in bit 1 (bus.pio's pin order), and its clocks less PAT_MIN_CLOCKS above them
#define PAT_SCL 1U
#define PAT_SDA 2U
static inline uint32_t pat_clocks(uint32_t word) { return (word >> 2) + PAT_MIN_CLOCKS; }

struct pat_item {
    uint8_t value;
    uint8_t bits;       // 8, or 1-7: the byte is cut short after so many, without an acknowledge
    bool start, stop;   // a START (or repeated START) before it, a STOP after it
    bool addr;          // an address: value is the byte as sent
    bool ack;
    bool count;         // the value counts up with each transaction
    bool uart;          // no I2C: a UART frame (8N1) on SDA while SCL rests
    bool spike_sda, spike_scl;
    uint16_t stretch_us;  // SCL held low so much longer before its first bit
};

struct pat_script {
    struct pat_item item[PAT_ITEMS];
    unsigned n;
};

struct pat_cfg {
    uint32_t speed;     // bits a second
    uint32_t pause_us;  // both lines high after the transaction
    bool swap;          // SDA on SCL's pin and the other way round
    bool open_drain;    // words drive the pins' directions: 1 pulls low
};

// The decoder's own notation (docs/scpi.md DEC:DATA?): "S50W+ 12+ 34-P". bench/i2c-source/README.md has the rest.
// NULL, or what is wrong with the text
const char *pat_parse(const char *text, struct pat_script *s);
// The transaction with this number, 0 the first, as the decoder shows it: no stretching, no spikes. Its length
size_t pat_text(const struct pat_script *s, uint32_t number, char *out, size_t size);
bool pat_counts(const struct pat_script *s);  // transactions differ
uint32_t pat_bit_clocks(uint32_t speed);
// The words of that transaction; 0 if they don't fit
unsigned pat_build(const struct pat_script *s, const struct pat_cfg *c, uint32_t number, uint32_t *word, unsigned max);

#endif
