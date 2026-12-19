// How long a settings save has been waiting on a running erase (settings.c). The start has a flag of its own:
// a time of 0 is a valid start, and forcing a "set" bit into it moved the start past `now` on half the saves.
#ifndef BUSY_WAIT_H
#define BUSY_WAIT_H

#include <stdbool.h>
#include <stdint.h>

struct busy_wait {
    bool on;
    uint32_t since;
};

// True while the wait is still within MAX_MS (the first call starts it); false once it has run out
static inline bool busy_wait_ok(struct busy_wait *b, uint32_t now, uint32_t max_ms) {
    if (!b->on) {
        b->on = true;
        b->since = now;
    }
    return now - b->since < max_ms;
}

static inline void busy_wait_end(struct busy_wait *b) { b->on = false; }

#endif
