// The USART0 link rate: one fixed rate, set at start-up in the main image and the loader, the same as the BLE bridge's
// (bridge/main/link_baud.h; tools/check_layout.py compares them). No negotiation: the
// pair is developed and updated together. Also the receive error counters, which say whether the rate is too high for
// the receive ring. Hardware-free; docs/scpi.md "Over BLE (USART0)".
#ifndef UART_BAUD_H
#define UART_BAUD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef UART_LINK_BAUD  // cmake -DUART_BAUD=921600 for the experiment, with the bridge built the same (docs/scpi.md)
#define UART_LINK_BAUD 1500000U  // 460800 until 2026-12-03 (loader V13): a BLE read is mostly this line's time
#endif

// BAUD register value (INTDIV.FRADIV, 16x oversampling) for a rate: clk / baud, rounded to the nearest 1/16 of a divider step
static inline uint32_t ub_div(uint32_t clk, uint32_t baud) { return (clk + baud / 2U) / baud; }

struct uart_stats {
    uint32_t rx_n, bad_n, over_n;  // bytes, framing or noise events seen, overrun events seen or ring laps suspected
    uint32_t pauses, pause_ms_max, pause_timeouts;  // XOFF pauses of our TX (uart_flow.c): started, the longest in ms, ended by timeout
};

// Main loop (uart_rx.c): n bytes taken from the DMA ring; bad = a framing or noise event was seen, over = an overrun event, or
// the ring was suspected of lapping (one event is counted once, however many passes see its sticky flag: uart_rx.c)
static inline void ub_add(struct uart_stats *u, uint32_t n, bool bad, bool over) {
    u->rx_n += n;
    if (bad) u->bad_n++;
    if (over) u->over_n++;
}

// A command line from the main loop: true if it was ours (the reply, without line end, is in reply). Over USART0 only:
//   :SYSTem:UART:BAUD?   ->  <rate>,<bytes received>,<framing or noise errors>,<overruns>,<pauses>,<longest pause ms>,<pause timeouts>
bool ub_line(const struct uart_stats *u, const char *line, size_t len, char *reply, size_t cap);

#endif
