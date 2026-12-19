#include "line_rx.h"

void line_rx_byte(struct line_rx *r, char c, bool error) {
    if (error) r->skip = true;  // a byte before this one was lost: the line is damaged
    if (c == '\n') {
        if (r->skip || r->head - r->tail >= LINE_RX_SLOTS - 1U) {  // the last slot is the one being filled
            r->lost++;
        } else {
            r->slot[r->head % LINE_RX_SLOTS][r->len] = '\0';
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            r->head++;
        }
        r->len = 0;
        r->skip = false;
        return;
    }
    if (r->skip || c == '\r') return;
    if (r->len < SCPI_LINE_MAX) r->slot[r->head % LINE_RX_SLOTS][r->len++] = c;
    else r->skip = true;
}

const char *line_rx_peek(struct line_rx *r) {
    return r->head == r->tail ? NULL : r->slot[r->tail % LINE_RX_SLOTS];
}

void line_rx_release(struct line_rx *r) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);  // the line has been run before its slot can be refilled
    r->tail++;
}
