#include "uart_rx.h"

void uart_rx_init(struct uart_rx *r, const volatile uint8_t *buf, uint32_t size) {
    r->buf = buf;
    r->size = size;
    r->tail = 0;
    r->st = (struct uart_stats){0};
    r->ctl = NULL;
    r->prev_bad = r->prev_over = false;
#ifndef FLASH_FOR_LOADER
    r->room = NULL;
    r->held_wrap = false;
#endif
}

uint32_t uart_rx_poll(struct uart_rx *r, uint32_t cnt, bool tc, bool bad, bool over, uart_rx_sink sink) {
    uint32_t head = (r->size - (cnt > r->size ? r->size : cnt)) % r->size;  // the next byte the DMA will store
    bool behind = head < r->tail;                                          // it has wrapped past the end since the last pass
    uint32_t n = behind ? r->size - r->tail + head : head - r->tail;
#ifndef FLASH_FOR_LOADER
    // Bytes left behind a wrap last pass: the ring must still be behind them, and a new wrap would have passed them
    bool lap = r->held_wrap ? tc || !behind : tc != behind;
#else
    bool lap = tc != behind;
#endif
    bool new_bad = bad && (!r->prev_bad || n > 0), new_over = over && (!r->prev_over || n > 0);
    r->prev_bad = bad;
    r->prev_over = over;
#ifndef FLASH_FOR_LOADER  // the loaders keep their bytes until loader V11
    if (lap) sink('\r', true);  // bytes were lost: the line under way and the one the rest continues are dropped whole
#endif
    for (uint32_t i = 0; i < n; i++) {
        uint8_t c = r->buf[r->tail];
#ifndef FLASH_FOR_LOADER  // the line queue full: the rest waits in the ring (at 1.5 Mbaud a batch of queries outran it)
        if (c == '\n' && r->room && !new_bad && !lap && !r->room()) {
            n = i;
            break;
        }
#endif
        r->tail = r->tail + 1U == r->size ? 0U : r->tail + 1U;
        bool last_bad = new_bad && i == n - 1U;
        if (c == UART_XON || c == UART_XOFF) {
            if (last_bad) sink('\r', true);  // a flow byte with a framing error is noise: only its damage is kept
            else if (r->ctl) r->ctl(c, &r->st);
            continue;
        }
#ifndef FLASH_FOR_LOADER  // the event's byte may be any of the pass: every line it touched is dropped (review P14)
        sink((char)c, new_bad);
#else
        sink((char)c, last_bad);
#endif
    }
    if (new_bad && n == 0) sink('\r', true);  // the event's byte went by in an earlier pass: the line under way is damaged
#ifndef FLASH_FOR_LOADER
    r->held_wrap = r->tail > head;
#endif
    ub_add(&r->st, n, new_bad, new_over || lap);
    return n;
}
