// USART0 reception by DMA into a RAM ring, drained by polling the DMA's remaining-count register: no interrupt per
// byte, so the USART's one-byte receive buffer is never waiting on the CPU. Hardware-free (the registers are read by
// uart_dma.c and passed in), host-tested on a fake counter (tests/test_uart_rx.c). Used by the main image and the loader.
#ifndef UART_RX_H
#define UART_RX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "uart_baud.h"

// The ring: 2 KB is 13.6 ms of 1.5 Mbaud (44 ms of 460800); the bridge sends at the radio's pace, short bursts at line rate. What fills it between two passes of the main loop: a frame drawn
// (about 7 ms) or an Auto Setup step; a flash erase in the loader (45 ms typical, 800 ms worst) is not covered and is not
// meant to be: oscupdate.py sends nothing while the loader writes flash (AGENTS.md), and a line lost to it is sent again.
#define UART_RX_RING 2048U

// Flow control from the bridge (docs/scpi.md "Over BLE (USART0)"): XOFF stops our transmitter, XON lets it go on. Neither is
// ever part of a command or of base64 text, so they are taken out of the stream here, before the line receiver sees them.
#define UART_XON 0x11U
#define UART_XOFF 0x13U

typedef void (*uart_rx_sink)(char c, bool error);
typedef void (*uart_rx_ctl)(uint8_t c, struct uart_stats *st);  // an XON or XOFF byte (main context); NULL: dropped
typedef bool (*uart_rx_room)(void);  // false: a line's '\n' and what follows stay in the ring for a later pass

struct uart_rx {
    const volatile uint8_t *buf;  // the DMA's memory, UART_RX_RING bytes (the test's: any size)
    uint32_t size, tail;          // tail: the next byte to take
    struct uart_stats st;
    uart_rx_ctl ctl;
    bool prev_bad, prev_over;  // the flags as the last pass saw them: a sticky flag is one event, not one per pass
#ifndef FLASH_FOR_LOADER
    uart_rx_room room;  // NULL: every byte is taken (the loaders)
    bool held_wrap;     // bytes were left before the end while the DMA had wrapped past it (its flag already cleared)
#endif
};

void uart_rx_init(struct uart_rx *r, const volatile uint8_t *buf, uint32_t size);

// One pass of the main loop. cnt: the DMA channel's remaining-transfer count (size down to 1, then size again: circular);
// tc: its transfer-complete flag (the ring wrapped since the flag was last cleared); bad, over: the USART's framing or
// noise and overrun flags, as seen in STAT0 (read BEFORE cnt: see below). Every byte stored since the last pass goes to sink
// (error true for the last one when a new framing or noise event was seen: the line it ends is damaged and dropped whole; with
// no byte to blame, a damaged CR goes to the sink instead). XON and XOFF bytes go to r->ctl and not to the sink. Returns the
// bytes taken from the ring (flow bytes included).
//
// The flags are sticky: they are cleared by reading STAT0 and then DATA (GD32F30x User Manual Rev 3.4, USART_STAT0, p. 457:
// FERR, NERR, ORERR "clear by reading the USART_STAT0 and USART_DATA registers one by one"), and DATA is read by the DMA, never
// by us. So our STAT0 read arms the clear and the next byte the DMA stores completes it. A flag seen again by the next pass
// with no byte stored in between is therefore the same event; one seen after bytes arrived, or after a pass that saw it clear,
// is a new one. That holds because STAT0 is read before cnt: any byte counted by the next pass was read after that STAT0 read.
// A flag that disagrees with the pointers (wrapped but not behind the tail, or behind it without a wrap) means the ring may
// have lapped, or that the flag was read just across a wrap: counted as an overrun, the bytes are delivered all the same, after a
// damaged CR (as for a framing error) so the line receiver drops the line under way and the one the rest continues (the main image;
// the loaders keep the old behaviour until V11: their update lines carry a CRC and an offset).
uint32_t uart_rx_poll(struct uart_rx *r, uint32_t cnt, bool tc, bool bad, bool over, uart_rx_sink sink);

#endif
