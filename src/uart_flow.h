// Flow control toward the scope's TX on USART0, from the BLE bridge (XON/XOFF, in-band): the bridge's radio drains slower than
// 1.5 Mbaud line fills, so it sends XOFF (0x13) when its buffer is high and XON (0x11) when it is low (bridge/main/flow.h). While paused no new transmit chunk starts (at most one, 256 bytes, is in flight); the bridge repeats XOFF while it
// holds us, so a pause that is not refreshed for UART_FLOW_TIMEOUT_MS ends by itself (a lost XON, or a bridge that reset) and is
// counted. Hardware-free; host-tested (tests/test_uart_flow.c, test_flow_link.c). docs/scpi.md "Over BLE (USART0)".
#ifndef UART_FLOW_H
#define UART_FLOW_H

#include <stdbool.h>
#include <stdint.h>

#include "uart_baud.h"

#define UART_FLOW_TIMEOUT_MS 1000U  // the bridge repeats XOFF every 250 ms (flow.h there)

struct uart_flow {
    volatile bool paused;   // read by the USART interrupt, written only in the main loop
    volatile bool resumed;  // a pause ended since uart_flow_take_resume()
    uint32_t now;           // the main loop's clock as of the last tick
    uint32_t began, last_xoff;
};

// Main loop, once per pass before the received bytes are taken: the clock, and the pause's timeout
void uart_flow_tick(struct uart_flow *f, struct uart_stats *st, uint32_t now_ms);
// An XON or XOFF byte taken from the stream (main loop)
void uart_flow_ctl(struct uart_flow *f, struct uart_stats *st, uint8_t c);
// True once after a pause ended (the transmitter must be started again)
bool uart_flow_take_resume(struct uart_flow *f);

#endif
