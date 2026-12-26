// The source's text commands and state, without hardware (tests/test_i2c_source.c, tests/i2c_source_host.c).
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef COMMAND_H
#define COMMAND_H

#include "pattern.h"

#define SRC_VERSION "1"
#define SRC_LINE (PAT_TEXT + 32U)
#define SRC_REPLY 2048U  // `list`, the longest

enum src_state { SRC_IDLE, SRC_RUN, SRC_ONCE, SRC_STOPPING };  // but for IDLE, the lines are driven

struct source {
    struct pat_script script;
    struct pat_cfg cfg;
    enum src_state state;
    uint32_t count;  // transactions of this script sent whole; the next one's number, and what # sends
    uint32_t word[PAT_WORDS];
    unsigned words;      // of the transaction that is sent, or sent next
    char text[PAT_TEXT];  // the script, as given
};

// The hardware's part, main.c's (or a test's)
struct src_hw {
    const char *pins;             // "SCL=GP12 SDA=GP13"
    void (*start)(struct source *s);  // drives the lines and sends word[]
    unsigned (*lines)(void);      // both pins' levels as read, SCL's in bit 0, SDA's in bit 1
    void (*leave)(void);          // reboots into the flash's firmware
};

void src_init(struct source *s);
// One command line, without its end; the reply, one line but for `help` and `list`, without its end
void src_command(struct source *s, const struct src_hw *hw, const char *line, char *reply, size_t size);
// A transaction and its pause are over. True: word[] holds the next one, send it; false: let the lines go
bool src_sent(struct source *s);
void src_dropped(struct source *s);  // USB went away: what was under way isn't counted

#endif
