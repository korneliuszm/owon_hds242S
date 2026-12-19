// Command lines from a byte stream (USART0), queued in a ring of LINE_RX_SLOTS - 1 waiting lines. A line that
// arrives with the ring full, or after a receive error, is dropped whole (counted in lost). Hardware-free: the
// loader (update.c) and the main image (uart_scpi.c) both feed it from their USART0 interrupt.
#ifndef LINE_RX_H
#define LINE_RX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scpi.h"

// A power of two. The loader's 32 hold a whole update window (about 24 lines, back to back): at 1.5 Mbaud a line comes in
// 1.7 ms, faster than the loader runs one, and 4 lost lines (-363; 2026-12-03). Its RAM is the main image's once that runs.
#ifdef FLASH_FOR_LOADER
#define LINE_RX_SLOTS 32U
#else
#define LINE_RX_SLOTS 4U
#endif
struct line_rx {
    char slot[LINE_RX_SLOTS][SCPI_LINE_MAX + 1];
    volatile size_t len;      // bytes of the line being received, in slot[head % LINE_RX_SLOTS]
    volatile uint32_t head;   // lines completed
    volatile uint32_t tail;   // lines taken: head - tail wait
    volatile bool skip;       // drop bytes up to the next '\n'
    volatile uint32_t lost;
};
void line_rx_byte(struct line_rx *r, char c, bool error);  // from the RX interrupt
static inline bool line_rx_full(const struct line_rx *r) { return r->head - r->tail >= LINE_RX_SLOTS - 1U; }  // a '\n' now is lost
const char *line_rx_peek(struct line_rx *r);               // oldest waiting line (no "\r\n"), or NULL
void line_rx_release(struct line_rx *r);                   // main context, once that line has been run

#endif
